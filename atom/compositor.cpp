// Sample current animated window boxes so bridges stay attached during a drag.
#include "compositor-shader.hpp"
#include "interaction.hpp"
#include "lava.hpp"
#include "state.hpp"
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <drm_fourcc.h>
#include <filesystem>
#include <fstream>
#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/Texture.hpp>
#include <hyprland/src/render/pass/Pass.hpp>
#include <hyprland/src/render/pass/TexPassElement.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <json-c/json.h>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <vector>

#ifndef ATOM_BUILD_ID
#define ATOM_BUILD_ID "development"
#endif

namespace {
using Clock = std::chrono::steady_clock;
constexpr int pixelSize = 6;
std::filesystem::path folder;
CHyprSignalListener stageListener;
CHyprSignalListener preListener;
SP<CEventLoopTimer> timer;
bool reduced = false;
double epochMs = 0;
pid_t ownerPid = 0;
std::set<std::string> tokens;
std::map<std::string, std::string> nodeColors;
std::array<std::array<float, 3>, 5> colors{};
std::filesystem::file_time_type stateStamp{};
struct Surface {
    SP<Render::ITexture> texture;
    GLuint framebuffer = 0;
    int width = 0, height = 0;

    Surface() = default;
    Surface(const Surface&) = delete;
    Surface& operator=(const Surface&) = delete;
    ~Surface() {
        if (framebuffer)
            glDeleteFramebuffers(1, &framebuffer);
    }
};
std::map<MONITORID, Surface> surfaces;
std::vector<PHLMONITORREF> previousMonitors;
GLuint program = 0, vertexArray = 0;
std::map<std::string, AtomInteraction::Contact> contacts;
std::set<std::string> selectedContacts;
std::map<std::string, AtomInteraction::Pigment> pigmentState;
double pigmentUpdated = -1;
uint64_t frames = 0;
double rasterMs = 0;
Clock::time_point reportAt{};

GLuint compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char message[4096]{};
        glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
        glDeleteShader(shader);
        throw std::runtime_error(std::string("Atom shader: ") + message);
    }
    return shader;
}
struct CompiledShader {
    GLuint id;
    CompiledShader(GLenum type, const char* source) : id(compile(type, source)) {}
    CompiledShader(const CompiledShader&) = delete;
    CompiledShader& operator=(const CompiledShader&) = delete;
    ~CompiledShader() {
        glDeleteShader(id);
    }
};

void prepareProgram() {
    CompiledShader vertex(GL_VERTEX_SHADER, AtomShader::vertex);
    CompiledShader fragment(GL_FRAGMENT_SHADER, AtomShader::fragment);
    program = glCreateProgram();
    glAttachShader(program, vertex.id);
    glAttachShader(program, fragment.id);
    glLinkProgram(program);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char message[4096]{};
        glGetProgramInfoLog(program, sizeof(message), nullptr, message);
        glDeleteProgram(program);
        program = 0;
        throw std::runtime_error(std::string("Atom: field program failed to link: ") + message);
    }
    glGenVertexArrays(1, &vertexArray);
}
struct GLState {
    GLint drawFB, readFB, viewport[4], shader, vao, activeTexture, texture0, activeBinding,
        scissor[4];
    GLfloat clearColor[4];
    std::array<GLenum, 5> capabilities{GL_BLEND, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_DEPTH_TEST,
                                       GL_CULL_FACE};
    std::array<GLboolean, 5> enabled;
    GLState() {
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFB);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFB);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_CURRENT_PROGRAM, &shader);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &activeBinding);
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture0);
        glGetIntegerv(GL_SCISSOR_BOX, scissor);
        glGetFloatv(GL_COLOR_CLEAR_VALUE, clearColor);
        for (size_t i = 0; i < capabilities.size(); i++)
            enabled[i] = glIsEnabled(capabilities[i]);
    }
    GLState(const GLState&) = delete;
    GLState& operator=(const GLState&) = delete;
    ~GLState() {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFB);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFB);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glUseProgram(shader);
        glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture0);
        glActiveTexture(activeTexture);
        glBindTexture(GL_TEXTURE_2D, activeBinding);
        glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
        glClearColor(clearColor[0], clearColor[1], clearColor[2], clearColor[3]);
        for (size_t i = 0; i < capabilities.size(); i++) {
            if (enabled[i])
                glEnable(capabilities[i]);
            else
                glDisable(capabilities[i]);
        }
    }
};
std::vector<CBox> subtract(const CBox& r, const CBox& cover) {
    double l = std::max(r.x, cover.x), t = std::max(r.y, cover.y);
    double right = std::min(r.x + r.w, cover.x + cover.w),
           bottom = std::min(r.y + r.h, cover.y + cover.h);
    if (right <= l || bottom <= t)
        return {r};
    std::vector<CBox> parts;
    for (const auto& part : std::array<CBox, 4>{{{r.x, r.y, r.w, t - r.y},
                                                 {r.x, bottom, r.w, r.y + r.h - bottom},
                                                 {r.x, t, l - r.x, bottom - t},
                                                 {right, t, r.x + r.w - right, bottom - t}}})
        if (part.w > 0 && part.h > 0)
            parts.push_back(part);
    return parts;
}
class FieldPass final : public IPassElement {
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
    float phase = 0;
    std::array<std::array<float, 3>, 5> palette;
    bool needsLiveBlur() override {
        return false;
    }
    bool needsPrecomputeBlur() override {
        return false;
    }
    bool undiscardable() override {
        return true;
    }
    const char* passName() override {
        return "AtomStandaloneFieldPass";
    }
    ePassElementType type() override {
        return EK_CUSTOM;
    }
    std::vector<UP<IPassElement>> draw() override {
        auto begin = Clock::now();
        auto& surface = surfaces[monitor->m_id];
        // Render at one sample per visible pixel block, then upscale without filtering.
        int width = std::max(1, int(std::ceil(monitor->m_size.x / pixelSize)));
        int height = std::max(1, int(std::ceil(monitor->m_size.y / pixelSize)));
        {
            GLState previous;
            if (!surface.texture || surface.width != width || surface.height != height) {
                std::vector<uint8_t> empty(size_t(width) * height * 4, 0);
                surface.texture = g_pHyprRenderer->createTexture(
                    DRM_FORMAT_ABGR8888, empty.data(), width * 4, Vector2D(width, height));
                surface.width = width;
                surface.height = height;
                if (!surface.framebuffer)
                    glGenFramebuffers(1, &surface.framebuffer);
                glBindFramebuffer(GL_FRAMEBUFFER, surface.framebuffer);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                       surface.texture->m_texID, 0);
            } else
                glBindFramebuffer(GL_FRAMEBUFFER, surface.framebuffer);
            if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
                std::ofstream(folder / "compositor-error")
                    << "Atom: incomplete GPU field framebuffer "
                    << glCheckFramebufferStatus(GL_FRAMEBUFFER)
                    << " texture=" << surface.texture->m_texID << " GL=" << glGetError();
                return {};
            }
            glViewport(0, 0, width, height);
            for (GLenum cap : previous.capabilities)
                glDisable(cap);
            glUseProgram(program);
            glBindVertexArray(vertexArray);
            auto uniform = [](const char* name) { return glGetUniformLocation(program, name); };
            glUniform2f(uniform("extent"), monitor->m_size.x, monitor->m_size.y);
            glUniform2f(uniform("origin"), monitor->m_position.x, monitor->m_position.y);
            glUniform2f(uniform("rasterSize"), width, height);
            glUniform1f(uniform("phase"), phase);
            glUniform1i(uniform("nodeCount"), nodes.size() / 4);
            glUniform4fv(uniform("nodes[0]"), nodes.size() / 4, nodes.data());
            glUniform4fv(uniform("nodeColors[0]"), dyes.size() / 4, dyes.data());
            glUniform4fv(uniform("drops[0]"), drops.size() / 4, drops.data());
            if (!links.empty())
                glUniform4fv(uniform("links[0]"), links.size() / 4, links.data());
            glUniform4fv(uniform("areas[0]"), areas.size() / 4, areas.data());
            glUniform4fv(uniform("effects[0]"), effects.size() / 4, effects.data());
            glUniform4fv(uniform("pulls[0]"), pulls.size() / 4, pulls.data());
            if (!dynamics.empty())
                glUniform4fv(uniform("dynamics[0]"), dynamics.size() / 4, dynamics.data());
            if (!exchanges.empty())
                glUniform4fv(uniform("exchanges[0]"), exchanges.size() / 4, exchanges.data());
            glUniform1i(uniform("edgeCount"), edges.size() / 4);
            if (!edges.empty())
                glUniform4fv(uniform("edges[0]"), edges.size() / 4, edges.data());
            glUniform3fv(uniform("palette[0]"), 5, palette[0].data());
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glEnable(GL_SCISSOR_TEST);
            glClearColor(0, 0, 0, 0);
            for (const auto& r : masks) {
                auto xs = [&](double x) {
                    return std::clamp(
                        int(std::ceil((x - monitor->m_position.x) / monitor->m_size.x * width -
                                      .5)),
                        0, width);
                };
                auto ys = [&](double y) {
                    return std::clamp(
                        int(std::ceil((y - monitor->m_position.y) / monitor->m_size.y * height -
                                      .5)),
                        0, height);
                };
                int l = xs(r.x), t = ys(r.y), right = xs(r.x + r.w), bottom = ys(r.y + r.h);
                if (right > l && bottom > t) {
                    glScissor(l, t, right - l, bottom - t);
                    glClear(GL_COLOR_BUFFER_BIT);
                }
            }
        }
        CTexPassElement::SRenderData data;
        data.tex = surface.texture;
        data.box = {0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y};
        bool nearest = g_pHyprRenderer->m_renderData.useNearestNeighbor;
        g_pHyprRenderer->m_renderData.useNearestNeighbor = true;
        g_pHyprRenderer->draw(data, g_pHyprRenderer->renderData().damage);
        g_pHyprRenderer->m_renderData.useNearestNeighbor = nearest;
        frames++;
        rasterMs += std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
        return {};
    }
};

void readState() {
    const auto path = folder / "compositor-state.json";
    std::error_code error;
    const auto stamp = std::filesystem::last_write_time(path, error);
    if (error) {
        tokens.clear();
        return;
    }
    if (stamp == stateStamp) {
        if (ownerPid > 0 && kill(ownerPid, 0) < 0 && errno == ESRCH)
            tokens.clear();
        return;
    }

    std::unique_ptr<json_object, decltype(&json_object_put)> root(
        json_object_from_file(path.c_str()), json_object_put);
    const auto next = AtomState::parse(root.get());
    if (!next)
        return;
    tokens = next->tokens;
    nodeColors = next->nodeColors;
    colors = next->palette;
    reduced = next->reduced;
    epochMs = next->epochMs;
    ownerPid = next->ownerPid;
    stateStamp = stamp;
}
struct Window {
    PHLWINDOW window;
    CBox box;
    int z;
    bool atom;
};
struct Point {
    std::string id;
    Vector2D center;
    float radius, alpha;
    int workspace;
    CBox box;
};
std::vector<Window> windows() {
    std::vector<Window> result;
    int z = 0;
    for (const auto& window : Desktop::windowState()->windows()) {
        ++z;
        if (!window->m_isMapped || window->isHidden() || !window->m_workspace)
            continue;
        if (!window->m_pinned && !window->m_workspace->m_visible)
            continue;
        auto box = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        if (!window->m_pinned) {
            auto offset = window->m_workspace->m_renderOffset->value() + window->m_floatingOffset;
            box.x += offset.x;
            box.y += offset.y;
        }
        if (box.w < 1 || box.h < 1)
            continue;
        int layer = (window->m_workspace->m_isSpecialWorkspace ? 200000 : 0) +
                    (window->m_isFloating ? 100000 : 0);
        result.push_back({window, box, layer + z, tokens.contains(window->m_title)});
    }
    return result;
}
std::vector<Point> visiblePoints(const std::vector<Window>& all) {
    std::vector<Point> points;
    for (const auto& w : all)
        if (w.atom && points.size() < AtomState::maxNodes) {
            float alpha = std::clamp(w.window->alphaTotal(), 0.f, 1.f);
            if (!w.window->m_pinned)
                alpha *= std::clamp(w.window->m_workspace->m_alpha->value(), 0.f, 1.f);
            points.push_back({w.window->m_title,
                              {w.box.x + w.box.w / 2, w.box.y + w.box.h / 2},
                              float(std::min(230., std::min(w.box.w, w.box.h) * .30)),
                              alpha,
                              int(w.window->m_workspace->m_id),
                              w.box});
        }
    std::ranges::sort(points, {}, &Point::id);
    return points;
}

class FrameBuilder {
  public:
    FrameBuilder(FieldPass& pass, const std::vector<Point>& points, double now)
        : m_pass(pass), m_points(points), m_now(now), m_charges(points.size(), 0),
          m_pulls(points.size(), {0, 0, 0, 0}), m_group(points.size()), m_volume(points.size(), 0) {
    }

    void populate() {
        addDrops();
        updateContacts();
        addConnections();
        exchangeVolume();
        updateColors();
    }

  private:
    struct Candidate {
        int a, b;
        float strength;
        double distance;
        float mergeAge;
        std::string key;
    };
    FieldPass& m_pass;
    const std::vector<Point>& m_points;
    double m_now;
    std::vector<Candidate> m_candidates;
    std::vector<double> m_charges;
    std::vector<std::array<float, 4>> m_pulls;
    std::vector<int> m_group;
    std::vector<AtomInteraction::ColorLink> m_colorLinks;
    std::vector<double> m_volume;

    void addDrops() {
        for (int i = 0; i < int(m_points.size()); i++) {
            uint32_t hash = 2166136261u;
            for (unsigned char c : m_points[i].id)
                hash = (hash ^ c) * 16777619u;
            float seed = float(hash % 1000) / 1000.f;
            const auto& box = m_points[i].box;
            auto cluster = AtomLava::cluster(seed, m_pass.phase, box.x, box.y, box.w, box.h);
            for (const auto& drop : cluster)
                m_pass.drops.insert(m_pass.drops.end(), {drop.x, drop.y, drop.r, 0});
        }
    }

    void updateContacts() {
        std::set<std::string> liveContacts;
        for (int a = 0; a < int(m_points.size()); a++)
            for (int b = a + 1; b < int(m_points.size()); b++) {
                if (m_points[a].workspace != m_points[b].workspace)
                    continue;
                const auto& ra = m_points[a].box;
                const auto& rb = m_points[b].box;
                double distance =
                    AtomInteraction::gap({ra.x, ra.y, ra.w, ra.h}, {rb.x, rb.y, rb.w, rb.h});
                std::string key = m_points[a].id + "/" + m_points[b].id + "@" +
                                  std::to_string(m_points[a].workspace);
                liveContacts.insert(key);
                auto& contact = contacts[key];
                contact.step(distance, m_now, reduced);
                auto delta = m_points[b].center - m_points[a].center;
                double span = std::hypot(delta.x, delta.y);
                if (span > 1) {
                    float amount = float(contact.attraction * (1 - .75 * contact.strength));
                    for (int i : {a, b})
                        if (amount > m_pulls[i][2]) {
                            float sign = i == a ? 1.f : -1.f;
                            m_pulls[i] = {
                                float(delta.x / span) * sign, float(delta.y / span) * sign, amount,
                                reduced
                                    ? 0.f
                                    : float(std::clamp(contact.approachSpeed / 900.0, -1.0, 1.0))};
                        }
                }
                if (contact.strength > 0 || contact.releasing)
                    m_candidates.push_back({a, b, float(contact.strength), distance,
                                            reduced          ? 1000.f
                                            : contact.merged ? float(m_now - contact.mergeAt)
                                                             : -1.f,
                                            key});
                for (int i : {a, b}) {
                    m_charges[i] = std::max(m_charges[i], contact.strength);
                }
            }
        std::erase_if(contacts,
                      [&](const auto& entry) { return !liveContacts.contains(entry.first); });
    }

    void addConnections() {
        std::vector<AtomInteraction::NetworkEdge> networkEdges;
        for (const auto& e : m_candidates)
            networkEdges.push_back({e.a, e.b, e.distance, selectedContacts.contains(e.key)});
        auto chosen = AtomInteraction::network(m_points.size(), networkEdges);
        selectedContacts.clear();
        for (int i = 0; i < int(m_group.size()); i++)
            m_group[i] = i;
        for (int index : chosen) {
            const auto& edge = m_candidates[index];
            int a = m_group[edge.a], b = m_group[edge.b];
            selectedContacts.insert(edge.key);
            const auto& aCenter = m_points[edge.a].center;
            const auto& bCenter = m_points[edge.b].center;
            m_pass.links.insert(m_pass.links.end(), {float(aCenter.x), float(aCenter.y),
                                                     float(bCenter.x), float(bCenter.y)});
            m_pass.edges.insert(m_pass.edges.end(),
                                {float(edge.a), float(edge.b), edge.strength, edge.mergeAge});
            const auto& contact = contacts.at(edge.key);
            m_pass.dynamics.insert(m_pass.dynamics.end(),
                                   {float(contact.releaseProgress),
                                    reduced ? 1000.f : float(m_now - contact.snapAt),
                                    float(std::max(contact.pulseEnergy, contact.releaseEnergy)),
                                    float(contact.releaseStrength)});
            m_colorLinks.push_back({edge.a, edge.b, contact.strength * contact.dyeBlend});
            for (int& g : m_group)
                if (g == b)
                    g = a;
        }
    }

    void exchangeVolume() {
        std::vector<double> degrees(m_points.size(), 0);
        for (size_t e = 0; e < m_pass.edges.size(); e += 4) {
            double weight = AtomInteraction::ramp(.65, 1.0, m_pass.edges[e + 2]);
            degrees[int(m_pass.edges[e])] += weight;
            degrees[int(m_pass.edges[e + 1])] += weight;
        }
        for (size_t e = 0; e < m_pass.edges.size(); e += 4) {
            int a = int(m_pass.edges[e]), b = int(m_pass.edges[e + 1]);
            double age = m_pass.edges[e + 3], strength = m_pass.edges[e + 2];
            auto flow = AtomInteraction::exchange(age, strength, !reduced);
            double area = std::pow(std::min(m_points[a].radius, m_points[b].radius), 2) /
                          std::max({1.0, degrees[a], degrees[b]});
            m_volume[a] += flow.a * area / (m_points[a].radius * m_points[a].radius);
            m_volume[b] += flow.b * area / (m_points[b].radius * m_points[b].radius);
            m_pass.exchanges.insert(
                m_pass.exchanges.end(),
                {float(flow.position), float(flow.bridge * area), reduced ? 0.f : float(age),
                 reduced ? 0.f : float(AtomInteraction::ramp(.65, 1.0, strength))});
        }
    }

    void updateColors() {
        std::vector<AtomInteraction::Pigment> basePigments, currentPigments;
        for (int i = 0; i < int(m_points.size()); i++) {
            const auto& p = m_points[i];
            m_pass.nodes.insert(m_pass.nodes.end(),
                                {float(p.center.x), float(p.center.y), p.radius, p.alpha});
            m_pass.areas.insert(m_pass.areas.end(),
                                {float(p.box.x), float(p.box.y), float(p.box.w), float(p.box.h)});
            m_pass.pulls.insert(m_pass.pulls.end(), m_pulls[i].begin(), m_pulls[i].end());
            m_pass.effects.insert(m_pass.effects.end(),
                                  {float(m_volume[i]), float(m_charges[i]), 0, float(m_group[i])});
            const auto found = nodeColors.find(p.id);
            const auto color = found == nodeColors.end() ? "theme" : found->second;
            std::array<float, 3> dye{};
            float custom = 0;
            int role = color == "accent" ? 1 : color == "cool" ? 2 : color == "secondary" ? 4 : -1;
            if (role >= 0) {
                for (int c = 0; c < 3; c++)
                    dye[c] = colors[role][c] / 255.f;
                custom = 1;
            } else if (color.size() == 7 && color[0] == '#' &&
                       color.find_first_not_of("0123456789abcdefABCDEF", 1) == std::string::npos) {
                unsigned rgb = std::stoul(color.substr(1), nullptr, 16);
                dye = {float((rgb >> 16) & 255) / 255.f, float((rgb >> 8) & 255) / 255.f,
                       float(rgb & 255) / 255.f};
                custom = 1;
            }
            if (!custom)
                for (int c = 0; c < 3; c++) {
                    float flow = (.5f + .5f * std::sin(m_pass.phase * .18f)) * .25f;
                    dye[c] = (colors[1][c] * (1 - flow) + colors[2][c] * flow) / 255.f;
                }
            AtomInteraction::Pigment linear{};
            for (int c = 0; c < 3; c++)
                linear[c] =
                    dye[c] <= .04045 ? dye[c] / 12.92 : std::pow((dye[c] + .055) / 1.055, 2.4);
            basePigments.push_back(linear);
            auto [it, inserted] = pigmentState.try_emplace(p.id, linear);
            currentPigments.push_back(it->second);
        }
        double colorDt = pigmentUpdated < 0 ? 0 : m_now - pigmentUpdated;
        pigmentUpdated = m_now;
        auto blended = AtomInteraction::blendColors(basePigments, currentPigments, m_colorLinks,
                                                    colorDt, reduced);
        std::set<std::string> visible;
        for (size_t i = 0; i < m_points.size(); i++) {
            visible.insert(m_points[i].id);
            pigmentState[m_points[i].id] = blended[i];
            for (double value : blended[i])
                m_pass.dyes.push_back(float(
                    value <= .0031308 ? value * 12.92 : 1.055 * std::pow(value, 1 / 2.4) - .055));
            m_pass.dyes.push_back(1);
        }
        std::erase_if(pigmentState, [&](const auto& e) { return !visible.contains(e.first); });
        for (size_t i = 0; i < 5; i++)
            for (int c = 0; c < 3; c++)
                m_pass.palette[i][c] = colors[i][c] / 255.f;
    }
};

std::vector<CBox> windowMasks(const std::vector<Window>& all) {
    std::vector<CBox> masks;
    for (const auto& w : all)
        if (!w.atom) {
            std::vector<CBox> pieces{w.box};
            for (const auto& atom : all)
                if (atom.atom && atom.z > w.z) {
                    std::vector<CBox> next;
                    for (const auto& piece : pieces) {
                        auto parts = subtract(piece, atom.box);
                        next.insert(next.end(), parts.begin(), parts.end());
                    }
                    pieces = std::move(next);
                }
            masks.insert(masks.end(), pieces.begin(), pieces.end());
        }
    return masks;
}

void reportStatus(const std::vector<Point>& points, int edgeCount) {
    if (Clock::now() - reportAt > std::chrono::seconds(1)) {
        auto* info = json_object_new_object();
        json_object_object_add(info, "frames", json_object_new_int64(frames));
        json_object_object_add(info, "meanSubmitMs",
                               json_object_new_double(frames ? rasterMs / frames : 0));
        json_object_object_add(info, "connections", json_object_new_int(edgeCount));
        json_object_object_add(info, "pixelSize", json_object_new_int(pixelSize));
        json_object_object_add(info, "material", json_object_new_string("lava-fill-and-rim"));
        json_object_object_add(info, "renderer", json_object_new_string("compositor-metaballs"));
        auto* list = json_object_new_array();
        for (const auto& p : points) {
            auto* n = json_object_new_object();
            json_object_object_add(n, "id", json_object_new_string(p.id.c_str()));
            json_object_object_add(n, "x", json_object_new_double(p.center.x));
            json_object_object_add(n, "y", json_object_new_double(p.center.y));
            json_object_array_add(list, n);
        }
        json_object_object_add(info, "nodes", list);
        json_object_to_file((folder / "compositor-status.json").c_str(), info);
        json_object_put(info);
        reportAt = Clock::now();
    }
}

void draw(PHLMONITOR monitor) {
    if (!monitor || !monitor->m_dpmsStatus)
        return;
    auto clear = [&]() {
        auto it = surfaces.find(monitor->m_id);
        if (it != surfaces.end()) {
            surfaces.erase(it);
        }
    };
    if (tokens.empty()) {
        clear();
        return;
    }
    auto all = windows();
    auto points = visiblePoints(all);
    if (points.empty()) {
        clear();
        return;
    }
    auto pass = makeUnique<FieldPass>();
    pass->monitor = monitor;
    double nowMs = std::chrono::duration<double, std::milli>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
    double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    pass->phase = reduced ? 0.f : float((nowMs - epochMs) * .0007);
    FrameBuilder(*pass, points, now).populate();
    pass->masks = windowMasks(all);
    int edgeCount = pass->edges.size() / 4;
    g_pHyprRenderer->m_renderPass.add(std::move(pass));
    reportStatus(points, edgeCount);
}
void tick(SP<CEventLoopTimer> self, void*) {
    auto before = stateStamp;
    auto oldTokens = tokens;
    readState();
    std::vector<PHLMONITOR> monitors;
    bool active = false;
    for (const auto& w : windows())
        if (w.atom) {
            active = true;
            break;
        }
    // A bridge may cross an output which contains neither terminal.
    if (active)
        for (const auto& m : State::monitorState()->monitors())
            if (m->m_dpmsStatus)
                monitors.push_back(m);
    bool changed = before != stateStamp || oldTokens != tokens;
    if (!reduced || changed)
        for (const auto& m : monitors)
            g_pHyprRenderer->damageMonitor(m);
    for (const auto& weak : previousMonitors)
        if (auto m = weak.lock()) {
            if (std::ranges::find(monitors, m) == monitors.end())
                g_pHyprRenderer->damageMonitor(m);
        }
    previousMonitors.clear();
    float refresh = 30;
    for (const auto& m : monitors) {
        previousMonitors.push_back(m);
        refresh = std::max(refresh, m->m_refreshRate);
    }
    int delay = monitors.empty() ? 250 : (reduced ? 100 : std::max(1, int(1000 / refresh)));
    self->updateTimeout(std::chrono::milliseconds(delay));
}
} // namespace

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}
APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE h) {
    (void)h;
    if (std::string(__hyprland_api_get_hash()) != __hyprland_api_get_client_hash())
        throw std::runtime_error("Atom: Hyprland headers do not match the running compositor");
    folder = std::filesystem::path(std::getenv("XDG_RUNTIME_DIR")) / "atom" /
             g_pCompositor->m_instanceSignature;
    std::filesystem::create_directories(folder);
    if (g_pHyprRenderer->type() != Render::IHyprRenderer::RT_GL)
        throw std::runtime_error("Atom currently requires Hyprland's OpenGL renderer");
    g_pHyprRenderer->glBackend()->makeEGLCurrent();
    prepareProgram();
    preListener = Event::bus()->m_events.render.preChecks.listen([](PHLMONITOR m) {
        bool active = surfaces.contains(m->m_id);
        if (!active)
            for (const auto& w : windows())
                if (w.atom && w.window->m_monitor.lock() == m) {
                    active = true;
                    break;
                }
        if (active)
            g_pHyprRenderer->damageMonitor(m);
    });
    stageListener = Event::bus()->m_events.render.stage.listen([](eRenderStage stage) {
        if (stage == RENDER_POST_WINDOWS)
            draw(g_pHyprRenderer->renderData().pMonitor.lock());
    });
    timer = makeShared<CEventLoopTimer>(std::chrono::milliseconds(1), tick, nullptr);
    g_pEventLoopManager->addTimer(timer);
    std::ofstream(folder / "compositor-ready") << ATOM_BUILD_ID;
    return {"atom", "One compositor-synchronous field across Atom terminals", "Atom",
            "0.1-" ATOM_BUILD_ID};
}
APICALL EXPORT void PLUGIN_EXIT() {
    stageListener.reset();
    preListener.reset();
    g_pHyprRenderer->m_renderPass.removeAllOfType("AtomStandaloneFieldPass");
    g_pHyprRenderer->glBackend()->makeEGLCurrent();
    if (program)
        glDeleteProgram(program);
    if (vertexArray)
        glDeleteVertexArrays(1, &vertexArray);
    if (timer) {
        timer->cancel();
        g_pEventLoopManager->removeTimer(timer);
    }
    timer.reset();
    surfaces.clear();
    std::filesystem::remove(folder / "compositor-ready");
}
