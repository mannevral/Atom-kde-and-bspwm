// One field, sampled once for the compositor frame. Window positions are the
// CURRENT animated positions, not asynchronously polled IPC goal coordinates.
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/pass/Pass.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <json-c/json.h>
#include <hyprland/src/state/MonitorState.hpp>
#include <csignal>
#include <cerrno>
#include <drm_fourcc.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>
#include "compositor-shader.hpp"
#include "interaction.hpp"
#include "lava.hpp"

#ifndef ATOM_BUILD_ID
#define ATOM_BUILD_ID "development"
#endif

namespace {
using Clock=std::chrono::steady_clock;
HANDLE handle;
std::filesystem::path folder;
CHyprSignalListener stageListener;
CHyprSignalListener preListener;
SP<CEventLoopTimer> timer;
bool reduced=false;
double epochMs=0;
pid_t ownerPid=0;
std::set<std::string> tokens;
std::map<std::string,std::string> nodeColors;
std::array<std::array<float,3>,5> colors{};
std::filesystem::file_time_type stateStamp{};
struct Surface { SP<Render::ITexture> texture; GLuint framebuffer=0; int width=0,height=0; };
std::map<MONITORID,Surface> surfaces;
std::vector<PHLMONITORREF> previousMonitors;
GLuint program=0,vertexArray=0;
std::map<std::string,AtomInteraction::Contact> contacts;
std::set<std::string> selectedContacts;
std::map<std::string,AtomInteraction::Pigment> pigmentState;
double pigmentUpdated=-1;
uint64_t frames=0;
double rasterMs=0;
Clock::time_point reportAt{};

GLuint compile(GLenum type,const char* source) {
    GLuint shader=glCreateShader(type);
    glShaderSource(shader,1,&source,nullptr);glCompileShader(shader);
    GLint ok=0;glGetShaderiv(shader,GL_COMPILE_STATUS,&ok);
    if(!ok) {
        char message[4096]{};glGetShaderInfoLog(shader,sizeof(message),nullptr,message);
        glDeleteShader(shader);throw std::runtime_error(std::string("Atom shader: ")+message);
    }
    return shader;
}
void prepareProgram() {
    GLuint vertex=compile(GL_VERTEX_SHADER,AtomShader::vertex);
    GLuint fragment=compile(GL_FRAGMENT_SHADER,AtomShader::fragment);
    program=glCreateProgram();glAttachShader(program,vertex);glAttachShader(program,fragment);
    glLinkProgram(program);glDeleteShader(vertex);glDeleteShader(fragment);
    GLint ok=0;glGetProgramiv(program,GL_LINK_STATUS,&ok);
    if(!ok)throw std::runtime_error("Atom: GPU field program failed to link");
    glGenVertexArrays(1,&vertexArray);
}
struct GLState {
    GLint drawFB,readFB,viewport[4],shader,vao,activeTexture,texture0,activeBinding,scissor[4];
    GLfloat clearColor[4];
    std::array<GLenum,5> capabilities{GL_BLEND,GL_SCISSOR_TEST,GL_STENCIL_TEST,GL_DEPTH_TEST,GL_CULL_FACE};
    std::array<GLboolean,5> enabled;
    GLState() {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING,&drawFB);glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING,&readFB);
        glGetIntegerv(GL_VIEWPORT,viewport);glGetIntegerv(GL_CURRENT_PROGRAM,&shader);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING,&vao);glGetIntegerv(GL_ACTIVE_TEXTURE,&activeTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&activeBinding);glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture0);glGetIntegerv(GL_SCISSOR_BOX,scissor);
        glGetFloatv(GL_COLOR_CLEAR_VALUE,clearColor);
        for(size_t i=0;i<capabilities.size();i++)enabled[i]=glIsEnabled(capabilities[i]);
    }
    ~GLState() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,drawFB);glBindFramebuffer(GL_READ_FRAMEBUFFER,readFB);
        glViewport(viewport[0],viewport[1],viewport[2],viewport[3]);glUseProgram(shader);glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE0);glBindTexture(GL_TEXTURE_2D,texture0);
        glActiveTexture(activeTexture);glBindTexture(GL_TEXTURE_2D,activeBinding);
        glScissor(scissor[0],scissor[1],scissor[2],scissor[3]);
        glClearColor(clearColor[0],clearColor[1],clearColor[2],clearColor[3]);
        for(size_t i=0;i<capabilities.size();i++) {
            if(enabled[i])glEnable(capabilities[i]);else glDisable(capabilities[i]);
        }
    }
};
std::vector<CBox> subtract(const CBox& r,const CBox& cover) {
    double l=std::max(r.x,cover.x),t=std::max(r.y,cover.y);
    double right=std::min(r.x+r.w,cover.x+cover.w),bottom=std::min(r.y+r.h,cover.y+cover.h);
    if(right<=l || bottom<=t)return {r};
    std::vector<CBox> parts;
    for(const auto& part:std::array<CBox,4>{{{r.x,r.y,r.w,t-r.y},{r.x,bottom,r.w,r.y+r.h-bottom},
                                         {r.x,t,l-r.x,bottom-t},{right,t,r.x+r.w-right,bottom-t}}})
        if(part.w>0 && part.h>0)parts.push_back(part);
    return parts;
}
class FieldPass final:public IPassElement {
  public:
    PHLMONITOR monitor;
    std::vector<float> nodes;
    std::vector<float> dyes;
    std::vector<float> areas;
    std::vector<float> drops;
    std::vector<float> links;
    std::vector<float> edges;
    std::vector<float> effects;
    std::vector<float> pulls;
    std::vector<float> dynamics;
    std::vector<float> exchanges;
    std::vector<CBox> masks;
    float phase=0;
    std::array<std::array<float,3>,5> palette;
    bool needsLiveBlur() override {return false;}
    bool needsPrecomputeBlur() override {return false;}
    bool undiscardable() override {return true;}
    const char* passName() override {return "AtomStandaloneFieldPass";}
    ePassElementType type() override {return EK_CUSTOM;}
    std::vector<UP<IPassElement>> draw() override {
        auto begin=Clock::now();
        auto& surface=surfaces[monitor->m_id];
        // A visibly stepped pixel grid, matching the supplied lavat reference.
        int width=std::max(1,int(std::ceil(monitor->m_size.x/6)));
        int height=std::max(1,int(std::ceil(monitor->m_size.y/6)));
        {
            GLState previous;
            if(!surface.texture || surface.width!=width || surface.height!=height) {
                std::vector<uint8_t> empty(size_t(width)*height*4,0);
                surface.texture=g_pHyprRenderer->createTexture(DRM_FORMAT_ABGR8888,
                    empty.data(),width*4,Vector2D(width,height));
                surface.width=width;surface.height=height;
                if(!surface.framebuffer)glGenFramebuffers(1,&surface.framebuffer);
                glBindFramebuffer(GL_FRAMEBUFFER,surface.framebuffer);
                glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,surface.texture->m_texID,0);
            } else glBindFramebuffer(GL_FRAMEBUFFER,surface.framebuffer);
            if(glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) {
                std::ofstream(folder/"compositor-error")<<"Atom: incomplete GPU field framebuffer "
                    <<glCheckFramebufferStatus(GL_FRAMEBUFFER)<<" texture="<<surface.texture->m_texID
                    <<" GL="<<glGetError();
                return {};
            }
            glViewport(0,0,width,height);
            for(GLenum cap:previous.capabilities)glDisable(cap);
            glUseProgram(program);glBindVertexArray(vertexArray);
            auto uniform=[](const char* name){return glGetUniformLocation(program,name);};
            glUniform2f(uniform("extent"),monitor->m_size.x,monitor->m_size.y);
            glUniform2f(uniform("origin"),monitor->m_position.x,monitor->m_position.y);
            glUniform2f(uniform("rasterSize"),width,height);
            glUniform1f(uniform("phase"),phase);
            glUniform1i(uniform("nodeCount"),nodes.size()/4);glUniform4fv(uniform("nodes[0]"),nodes.size()/4,nodes.data());
            glUniform4fv(uniform("nodeColors[0]"),dyes.size()/4,dyes.data());
            glUniform4fv(uniform("drops[0]"),drops.size()/4,drops.data());
            if(!links.empty())glUniform4fv(uniform("links[0]"),links.size()/4,links.data());
            glUniform4fv(uniform("areas[0]"),areas.size()/4,areas.data());
            glUniform4fv(uniform("effects[0]"),effects.size()/4,effects.data());
            glUniform4fv(uniform("pulls[0]"),pulls.size()/4,pulls.data());
            if(!dynamics.empty())glUniform4fv(uniform("dynamics[0]"),dynamics.size()/4,dynamics.data());
            if(!exchanges.empty())glUniform4fv(uniform("exchanges[0]"),exchanges.size()/4,exchanges.data());
            glUniform1i(uniform("edgeCount"),edges.size()/4);
            if(!edges.empty())glUniform4fv(uniform("edges[0]"),edges.size()/4,edges.data());
            glUniform3fv(uniform("palette[0]"),5,palette[0].data());
            glDrawArrays(GL_TRIANGLES,0,3);
            glEnable(GL_SCISSOR_TEST);glClearColor(0,0,0,0);
            for(const auto& r:masks) {
                auto xs=[&](double x){return std::clamp(int(std::ceil((x-monitor->m_position.x)/monitor->m_size.x*width-.5)),0,width);};
                auto ys=[&](double y){return std::clamp(int(std::ceil((y-monitor->m_position.y)/monitor->m_size.y*height-.5)),0,height);};
                int l=xs(r.x),t=ys(r.y),right=xs(r.x+r.w),bottom=ys(r.y+r.h);
                if(right>l && bottom>t) {glScissor(l,t,right-l,bottom-t);glClear(GL_COLOR_BUFFER_BIT);}
            }
        }
        CTexPassElement::SRenderData data;
        data.tex=surface.texture;data.box={0,0,monitor->m_transformedSize.x,monitor->m_transformedSize.y};
        bool nearest=g_pHyprRenderer->m_renderData.useNearestNeighbor;
        g_pHyprRenderer->m_renderData.useNearestNeighbor=true;
        g_pHyprRenderer->draw(data,g_pHyprRenderer->renderData().damage);
        g_pHyprRenderer->m_renderData.useNearestNeighbor=nearest;
        frames++;
        rasterMs+=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        return {};
    }
};

json_object* member(json_object* object,const char* key) {
    json_object* value=nullptr;
    if(object)json_object_object_get_ex(object,key,&value);
    return value;
}
void readState() {
    std::error_code error;
    auto stamp=std::filesystem::last_write_time(folder/"compositor-state.json",error);
    if(error) {tokens.clear();return;}
    if(stamp==stateStamp) {
        if(ownerPid>0 && kill(ownerPid,0)<0 && errno==ESRCH)tokens.clear();
        return;
    }
    auto* root=json_object_from_file((folder/"compositor-state.json").c_str());
    if(!root)return;
    auto* list=member(root,"tokens");
    std::set<std::string> next;
    for(size_t i=0;list && i<json_object_array_length(list) && i<16;i++)
        next.emplace(json_object_get_string(json_object_array_get_idx(list,i)));
    const char* names[]={"background","accent","cool","foreground","secondary"};
    auto* palette=member(root,"palette");
    bool valid=true;
    for(int i=0;i<5;i++) {
        auto* role=member(palette,names[i]);
        if(i==4 && !role)role=member(palette,"accent");
        const char* text=json_object_get_string(role);
        unsigned rgb=0;
        if(!text || std::strlen(text)!=7 || std::sscanf(text,"#%x",&rgb)!=1) {valid=false;break;}
        colors[i]={float((rgb>>16)&255),float((rgb>>8)&255),float(rgb&255)};
    }
    if(valid) {
        nodeColors.clear();
        for(const auto& token:next) {
            const char* color=json_object_get_string(member(member(root,"nodeColors"),token.c_str()));
            if(color)nodeColors[token]=color;
        }
        tokens=std::move(next);
        reduced=json_object_get_boolean(member(root,"reduced"));
        epochMs=json_object_get_double(member(root,"epochMs"));
        ownerPid=json_object_get_int(member(root,"ownerPid"));
        stateStamp=stamp;
    }
    json_object_put(root);
}
struct Window { PHLWINDOW window; CBox box; int z; bool atom; };
struct Point { std::string id; Vector2D center; float radius,alpha; int workspace; CBox box; };
std::vector<Window> windows() {
    std::vector<Window> result;
    int z=0;
    for(const auto& window:Desktop::windowState()->windows()) {
        ++z;
        if(!window->m_isMapped || window->isHidden() || !window->m_workspace)continue;
        if(!window->m_pinned && !window->m_workspace->m_visible)continue;
        auto box=window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if(!window->m_pinned) {
            auto offset=window->m_workspace->m_renderOffset->value()+window->m_floatingOffset;
            box.x+=offset.x;box.y+=offset.y;
        }
        if(box.w<1 || box.h<1)continue;
        int layer=(window->m_workspace->m_isSpecialWorkspace?200000:0)+(window->m_isFloating?100000:0);
        result.push_back({window,box,layer+z,tokens.contains(window->m_title)});
    }
    return result;
}
void draw(PHLMONITOR monitor) {
    if(!monitor || !monitor->m_dpmsStatus)return;
    auto clear=[&]() {
        auto it=surfaces.find(monitor->m_id);
        if(it!=surfaces.end()) {
            if(it->second.framebuffer)glDeleteFramebuffers(1,&it->second.framebuffer);
            surfaces.erase(it);
        }
    };
    if(tokens.empty()) {clear();return;}
    auto all=windows();
    std::vector<Point> points;
    for(const auto& w:all)if(w.atom && points.size()<16) {
        float alpha=std::clamp(w.window->alphaTotal(),0.f,1.f);
        if(!w.window->m_pinned)alpha*=std::clamp(w.window->m_workspace->m_alpha->value(),0.f,1.f);
        points.push_back({w.window->m_title,{w.box.x+w.box.w/2,w.box.y+w.box.h/2},
            float(std::min(230.,std::min(w.box.w,w.box.h)*.30)),alpha,
            int(w.window->m_workspace->m_id),w.box});
    }
    if(points.empty()) {clear();return;}
    std::ranges::sort(points,{},&Point::id);
    auto pass=makeUnique<FieldPass>();
    pass->monitor=monitor;
    double nowMs=std::chrono::duration<double,std::milli>(std::chrono::system_clock::now().time_since_epoch()).count();
    double now=std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    pass->phase=reduced?0.f:float((nowMs-epochMs)*.0007);
    std::vector<std::array<AtomLava::Drop,AtomLava::count>> drops(points.size());
    for(int i=0;i<int(points.size());i++) {
        uint32_t hash=2166136261u;for(unsigned char c:points[i].id)hash=(hash^c)*16777619u;
        float seed=float(hash%1000)/1000.f;
        const auto& box=points[i].box;
        drops[i]=AtomLava::cluster(seed,pass->phase,box.x,box.y,box.w,box.h);
        for(const auto& drop:drops[i])pass->drops.insert(pass->drops.end(),{drop.x,drop.y,drop.r,0});
    }
    struct Candidate {int a,b;float strength;double distance;float mergeAge;std::string key;};
    std::vector<Candidate> candidates;
    std::set<std::string> liveContacts;
    std::vector<double> charges(points.size(),0);
    std::vector<std::array<float,4>> pulls(points.size(),{0,0,0,0});
    for(int a=0;a<int(points.size());a++)for(int b=a+1;b<int(points.size());b++) {
        if(points[a].workspace!=points[b].workspace)continue;
        const auto& ra=points[a].box;const auto& rb=points[b].box;
        double distance=AtomInteraction::gap({ra.x,ra.y,ra.w,ra.h},{rb.x,rb.y,rb.w,rb.h});
        std::string key=points[a].id+"/"+points[b].id+"@"+std::to_string(points[a].workspace);
        liveContacts.insert(key);
        auto& contact=contacts[key];contact.step(distance,now,reduced);
        auto delta=points[b].center-points[a].center;
        double span=std::hypot(delta.x,delta.y);
        if(span>1) {
            float amount=float(contact.attraction*(1-.75*contact.strength));
            for(int i:{a,b})if(amount>pulls[i][2]) {
                float sign=i==a?1.f:-1.f;
                pulls[i]={float(delta.x/span)*sign,float(delta.y/span)*sign,amount,
                    reduced?0.f:float(std::clamp(contact.approachSpeed/900.0,-1.0,1.0))};
            }
        }
        if(contact.strength>0 || contact.releasing)candidates.push_back({a,b,float(contact.strength),distance,reduced?1000.f:contact.merged?float(now-contact.mergeAt):-1.f,key});
        for(int i:{a,b}) {
            charges[i]=std::max(charges[i],contact.strength);
        }
    }
    std::erase_if(contacts,[&](const auto& entry){return !liveContacts.contains(entry.first);});
    std::vector<AtomInteraction::NetworkEdge> networkEdges;
    for(const auto& e:candidates)networkEdges.push_back({e.a,e.b,e.distance,selectedContacts.contains(e.key)});
    auto chosen=AtomInteraction::network(points.size(),networkEdges);
    selectedContacts.clear();
    std::vector<int> group(points.size());
    std::vector<AtomInteraction::ColorLink> colorLinks;
    for(int i=0;i<int(group.size());i++)group[i]=i;
    for(int index:chosen) {
        const auto& edge=candidates[index];
        int a=group[edge.a],b=group[edge.b];
        selectedContacts.insert(edge.key);
        const auto& aCenter=points[edge.a].center;
        const auto& bCenter=points[edge.b].center;
        pass->links.insert(pass->links.end(),{float(aCenter.x),float(aCenter.y),float(bCenter.x),float(bCenter.y)});
        pass->edges.insert(pass->edges.end(),{float(edge.a),float(edge.b),edge.strength,edge.mergeAge});
        const auto& contact=contacts.at(edge.key);
        pass->dynamics.insert(pass->dynamics.end(),{float(contact.releaseProgress),
            reduced?1000.f:float(now-contact.snapAt),float(std::max(contact.pulseEnergy,contact.releaseEnergy)),float(contact.releaseStrength)});
        colorLinks.push_back({edge.a,edge.b,contact.strength*contact.dyeBlend});
        for(int& g:group)if(g==b)g=a;
    }
    std::vector<double> degrees(points.size(),0);
    std::vector<double> volume(points.size(),0);
    for(size_t e=0;e<pass->edges.size();e+=4) {
        double weight=AtomInteraction::ramp(.65,1.0,pass->edges[e+2]);
        degrees[int(pass->edges[e])]+=weight;degrees[int(pass->edges[e+1])]+=weight;
    }
    for(size_t e=0;e<pass->edges.size();e+=4) {
        int a=int(pass->edges[e]),b=int(pass->edges[e+1]);
        double age=pass->edges[e+3],strength=pass->edges[e+2];
        auto flow=AtomInteraction::exchange(age,strength,!reduced);
        double area=std::pow(std::min(points[a].radius,points[b].radius),2)/std::max({1.0,degrees[a],degrees[b]});
        volume[a]+=flow.a*area/(points[a].radius*points[a].radius);
        volume[b]+=flow.b*area/(points[b].radius*points[b].radius);
        pass->exchanges.insert(pass->exchanges.end(),{float(flow.position),float(flow.bridge*area),
            reduced?0.f:float(age),reduced?0.f:float(AtomInteraction::ramp(.65,1.0,strength))});
    }
    std::vector<AtomInteraction::Pigment> basePigments,currentPigments;
    for(int i=0;i<int(points.size());i++) {
        const auto& p=points[i];
        pass->nodes.insert(pass->nodes.end(),{float(p.center.x),float(p.center.y),p.radius,p.alpha});
        pass->areas.insert(pass->areas.end(),{float(p.box.x),float(p.box.y),float(p.box.w),float(p.box.h)});
        pass->pulls.insert(pass->pulls.end(),pulls[i].begin(),pulls[i].end());
        pass->effects.insert(pass->effects.end(),{float(volume[i]),
            float(charges[i]),0,float(group[i])});
        auto color=nodeColors[p.id];
        std::array<float,3> dye{};float custom=0;
        int role=color=="accent"?1:color=="cool"?2:color=="secondary"?4:-1;
        if(role>=0) {for(int c=0;c<3;c++)dye[c]=colors[role][c]/255.f;custom=1;}
        else if(color.size()==7 && color[0]=='#' && color.find_first_not_of("0123456789abcdefABCDEF",1)==std::string::npos) {
            unsigned rgb=std::stoul(color.substr(1),nullptr,16);
            dye={float((rgb>>16)&255)/255.f,float((rgb>>8)&255)/255.f,float(rgb&255)/255.f};custom=1;
        }
        if(!custom)for(int c=0;c<3;c++) {
            float flow=(.5f+.5f*std::sin(pass->phase*.18f))*.25f;
            dye[c]=(colors[1][c]*(1-flow)+colors[2][c]*flow)/255.f;
        }
        AtomInteraction::Pigment linear{};
        for(int c=0;c<3;c++)linear[c]=dye[c]<=.04045?dye[c]/12.92:std::pow((dye[c]+.055)/1.055,2.4);
        basePigments.push_back(linear);
        auto [it,inserted]=pigmentState.try_emplace(p.id,linear);currentPigments.push_back(it->second);
    }
    double colorDt=pigmentUpdated<0?0:now-pigmentUpdated;pigmentUpdated=now;
    auto blended=AtomInteraction::blendColors(basePigments,currentPigments,colorLinks,colorDt,reduced);
    std::set<std::string> visible;
    for(size_t i=0;i<points.size();i++) {
        visible.insert(points[i].id);pigmentState[points[i].id]=blended[i];
        for(double value:blended[i])pass->dyes.push_back(float(value<=.0031308?value*12.92:1.055*std::pow(value,1/2.4)-.055));
        pass->dyes.push_back(1);
    }
    std::erase_if(pigmentState,[&](const auto& e){return !visible.contains(e.first);});
    for(size_t i=0;i<5;i++)for(int c=0;c<3;c++)pass->palette[i][c]=colors[i][c]/255.f;
    for(const auto& w:all)if(!w.atom) {
        std::vector<CBox> pieces{w.box};
        for(const auto& atom:all)if(atom.atom && atom.z>w.z) {
            std::vector<CBox> next;
            for(const auto& piece:pieces) {
                auto parts=subtract(piece,atom.box);next.insert(next.end(),parts.begin(),parts.end());
            }
            pieces=std::move(next);
        }
        pass->masks.insert(pass->masks.end(),pieces.begin(),pieces.end());
    }
    int edgeCount=pass->edges.size()/4;
    g_pHyprRenderer->m_renderPass.add(std::move(pass));
    if(Clock::now()-reportAt>std::chrono::seconds(1)) {
        auto* info=json_object_new_object();
        json_object_object_add(info,"frames",json_object_new_int64(frames));
        json_object_object_add(info,"meanSubmitMs",json_object_new_double(frames?rasterMs/frames:0));
        json_object_object_add(info,"connections",json_object_new_int(edgeCount));
        json_object_object_add(info,"pixelSize",json_object_new_int(6));
        json_object_object_add(info,"material",json_object_new_string("lava-fill-and-rim"));
        json_object_object_add(info,"renderer",json_object_new_string("compositor-metaballs"));
        auto* list=json_object_new_array();
        for(const auto& p:points) {
            auto* n=json_object_new_object();
            json_object_object_add(n,"id",json_object_new_string(p.id.c_str()));
            json_object_object_add(n,"x",json_object_new_double(p.center.x));
            json_object_object_add(n,"y",json_object_new_double(p.center.y));
            json_object_array_add(list,n);
        }
        json_object_object_add(info,"nodes",list);
        json_object_to_file((folder/"compositor-status.json").c_str(),info);json_object_put(info);
        reportAt=Clock::now();
    }
}
void tick(SP<CEventLoopTimer> self,void*) {
    auto before=stateStamp;
    auto oldTokens=tokens;
    readState();
    std::vector<PHLMONITOR> monitors;
    bool active=false;
    for(const auto& w:windows())if(w.atom) {active=true;break;}
    // A bridge may cross an output which contains neither terminal.
    if(active)for(const auto& m:State::monitorState()->monitors())
        if(m->m_dpmsStatus)monitors.push_back(m);
    bool changed=before!=stateStamp || oldTokens!=tokens;
    if(!reduced || changed)for(const auto& m:monitors)g_pHyprRenderer->damageMonitor(m);
    for(const auto& weak:previousMonitors)if(auto m=weak.lock()) {
        if(std::ranges::find(monitors,m)==monitors.end())g_pHyprRenderer->damageMonitor(m);
    }
    previousMonitors.clear();
    float refresh=30;
    for(const auto& m:monitors) {previousMonitors.push_back(m);refresh=std::max(refresh,m->m_refreshRate);}
    int delay=monitors.empty()?250:(reduced?100:std::max(1,int(1000/refresh)));
    self->updateTimeout(std::chrono::milliseconds(delay));
}
}

APICALL EXPORT std::string PLUGIN_API_VERSION() { return HYPRLAND_API_VERSION; }
APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE h) {
    handle=h;
    if(std::string(__hyprland_api_get_hash())!=__hyprland_api_get_client_hash())
        throw std::runtime_error("Atom: Hyprland headers do not match the running compositor");
    folder=std::filesystem::path(std::getenv("XDG_RUNTIME_DIR"))/"atom"/g_pCompositor->m_instanceSignature;
    std::filesystem::create_directories(folder);
    if(g_pHyprRenderer->type()!=Render::IHyprRenderer::RT_GL)
        throw std::runtime_error("Atom currently requires Hyprland's OpenGL renderer");
    g_pHyprRenderer->glBackend()->makeEGLCurrent();
    prepareProgram();
    preListener=Event::bus()->m_events.render.preChecks.listen([](PHLMONITOR m) {
        bool active=surfaces.contains(m->m_id);
        if(!active)for(const auto& w:windows())if(w.atom && w.window->m_monitor.lock()==m) {active=true;break;}
        if(active)g_pHyprRenderer->damageMonitor(m);
    });
    stageListener=Event::bus()->m_events.render.stage.listen([](eRenderStage stage) {
        if(stage==RENDER_POST_WINDOWS)draw(g_pHyprRenderer->renderData().pMonitor.lock());
    });
    timer=makeShared<CEventLoopTimer>(std::chrono::milliseconds(1),tick,nullptr);
    g_pEventLoopManager->addTimer(timer);
    std::ofstream(folder/"compositor-ready")<<ATOM_BUILD_ID;
    return {"atom","One compositor-synchronous field across Atom terminals","Atom","0.1-" ATOM_BUILD_ID};
}
APICALL EXPORT void PLUGIN_EXIT() {
    stageListener.reset();preListener.reset();
    g_pHyprRenderer->m_renderPass.removeAllOfType("AtomStandaloneFieldPass");
    g_pHyprRenderer->glBackend()->makeEGLCurrent();
    for(auto& [id,surface]:surfaces)if(surface.framebuffer)glDeleteFramebuffers(1,&surface.framebuffer);
    if(program)glDeleteProgram(program);
    if(vertexArray)glDeleteVertexArrays(1,&vertexArray);
    if(timer) {timer->cancel();g_pEventLoopManager->removeTimer(timer);}
    timer.reset();
    surfaces.clear();
    std::filesystem::remove(folder/"compositor-ready");
}
