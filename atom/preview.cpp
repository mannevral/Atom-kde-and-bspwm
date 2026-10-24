// Optional offscreen preview: g++ atom/preview.cpp -o /tmp/atom-preview -lEGL -lGLESv2
#include "compositor-shader.hpp"
#include "interaction.hpp"
#include "lava.hpp"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
GLuint shader(GLenum type, const char* source) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &source, nullptr);
    glCompileShader(s);
    GLint ok;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        glDeleteShader(s);
        throw std::runtime_error(log);
    }
    return s;
}
class OffscreenContext {
  public:
    OffscreenContext(int width, int height) {
        try {
            display =
                eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
            EGLint major, minor;
            if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor))
                throw std::runtime_error("could not initialize EGL");
            if (!eglBindAPI(EGL_OPENGL_ES_API))
                throw std::runtime_error("could not bind OpenGL ES");
            const EGLint attributes[] = {EGL_SURFACE_TYPE,
                                         EGL_PBUFFER_BIT,
                                         EGL_RENDERABLE_TYPE,
                                         EGL_OPENGL_ES3_BIT,
                                         EGL_RED_SIZE,
                                         8,
                                         EGL_GREEN_SIZE,
                                         8,
                                         EGL_BLUE_SIZE,
                                         8,
                                         EGL_ALPHA_SIZE,
                                         8,
                                         EGL_NONE};
            EGLConfig config;
            EGLint count = 0;
            if (!eglChooseConfig(display, attributes, &config, 1, &count) || count == 0)
                throw std::runtime_error("no suitable EGL framebuffer configuration");
            const EGLint size[] = {EGL_WIDTH, width, EGL_HEIGHT, height, EGL_NONE};
            surface = eglCreatePbufferSurface(display, config, size);
            const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
            context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
            if (surface == EGL_NO_SURFACE || context == EGL_NO_CONTEXT ||
                !eglMakeCurrent(display, surface, surface, context))
                throw std::runtime_error("could not create the offscreen OpenGL context");
        } catch (...) {
            release();
            throw;
        }
    }

    ~OffscreenContext() {
        release();
    }
    OffscreenContext(const OffscreenContext&) = delete;
    OffscreenContext& operator=(const OffscreenContext&) = delete;

  private:
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;

    void release() {
        if (display == EGL_NO_DISPLAY)
            return;
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (context != EGL_NO_CONTEXT)
            eglDestroyContext(display, context);
        if (surface != EGL_NO_SURFACE)
            eglDestroySurface(display, surface);
        eglTerminate(display);
    }
};

class PreviewProgram {
  public:
    GLuint program = 0;

    PreviewProgram() {
        GLuint vertex = 0, fragment = 0;
        try {
            vertex = shader(GL_VERTEX_SHADER, AtomShader::vertex);
            fragment = shader(GL_FRAGMENT_SHADER, AtomShader::fragment);
            program = glCreateProgram();
            glAttachShader(program, vertex);
            glAttachShader(program, fragment);
            glLinkProgram(program);
            GLint linked = 0;
            glGetProgramiv(program, GL_LINK_STATUS, &linked);
            if (!linked) {
                char message[4096]{};
                glGetProgramInfoLog(program, sizeof(message), nullptr, message);
                throw std::runtime_error(std::string("shader link failed: ") + message);
            }
            glUseProgram(program);
            glGenVertexArrays(1, &vertexArray);
            glBindVertexArray(vertexArray);
        } catch (...) {
            glDeleteShader(vertex);
            glDeleteShader(fragment);
            glDeleteProgram(program);
            throw;
        }
        glDeleteShader(vertex);
        glDeleteShader(fragment);
    }

    ~PreviewProgram() {
        glDeleteProgram(program);
        glDeleteVertexArrays(1, &vertexArray);
    }
    PreviewProgram(const PreviewProgram&) = delete;
    PreviewProgram& operator=(const PreviewProgram&) = delete;

  private:
    GLuint vertexArray = 0;
};

int renderPreview(int argc, char** argv) {
    if (argc < 3 || argc > 6) {
        std::fprintf(stderr, "usage: atom-preview output-prefix phase [connection-strength] "
                             "[merge-age] [single|gap|three|four]\n");
        return 1;
    }
    bool single = argc >= 6 && std::string(argv[5]) == "single";
    int width = 200, height = single ? 60 : 120;
    OffscreenContext context(width, height);
    PreviewProgram renderer;
    const auto program = renderer.program;
    auto loc = [&](const char* name) { return glGetUniformLocation(program, name); };
    glUniform2f(loc("extent"), 1200, height * 6);
    glUniform2f(loc("origin"), 0, 0);
    glUniform2f(loc("rasterSize"), width, height);
    glUniform1f(loc("phase"), std::atof(argv[2]));
    float strength = argc >= 4 ? std::atof(argv[3]) : 1;
    float mergeAge = argc >= 5 ? std::atof(argv[4]) : 1000;
    auto option = [](const char* key, float fallback) {
        const char* v = std::getenv(key);
        return v ? float(std::atof(v)) : fallback;
    };
    float attraction = option("ATOM_PREVIEW_PULL", 0), speed = option("ATOM_PREVIEW_SPEED", 0);
    float pulls[] = {1, 0, attraction, speed, -1, 0, attraction, speed};
    float dynamics[] = {option("ATOM_PREVIEW_RELEASE", -1), option("ATOM_PREVIEW_RECOIL", 1000),
                        option("ATOM_PREVIEW_ENERGY", 0), 1};
    glUniform4fv(loc("pulls[0]"), 2, pulls);
    glUniform4fv(loc("dynamics[0]"), 1, dynamics);
    std::string layout = argc >= 6 ? argv[5] : "pair";
    int nodeCount = layout == "three" ? 3 : layout == "four" ? 4 : single ? 1 : 2;
    bool multi = nodeCount > 2;
    std::vector<float> nodes, areas, drops, links, edges, effects, exchangeData, dynamicData,
        pullData;
    for (int i = 0; i < nodeCount; i++) {
        float x = multi ? (i % 2) * 600.f : single ? 0.f : i * 600.f;
        float y = multi ? (i / 2) * 360.f : 0.f, w = single ? 1200.f : 600.f,
              h = multi ? 360.f : float(height * 6);
        if (layout == "gap" && i == 1) {
            x = 700;
            w = 500;
        }
        float radius = multi ? 108.f : 155.f;
        nodes.insert(nodes.end(), {x + w * .5f, y + h * .5f, radius, 1});
        areas.insert(areas.end(), {x, y, w, h});
        auto cluster = AtomLava::cluster(i == 0 ? .13f : .68f, std::atof(argv[2]), x, y, w, h);
        for (const auto& d : cluster)
            drops.insert(drops.end(), {d.x, d.y, d.r, 0});
        effects.insert(effects.end(), {0, strength, 0, strength > 0 ? 0.f : float(i)});
        pullData.insert(pullData.end(), {i == 0 ? 1.f : -1.f, 0, attraction, speed});
    }
    bool moving = option("ATOM_PREVIEW_MOTION", 1) > 0;
    std::vector<AtomInteraction::NetworkEdge> candidates;
    if (strength > 0)
        for (int a = 0; a < nodeCount; a++)
            for (int b = a + 1; b < nodeCount; b++)
                candidates.push_back({a, b, 0, false});
    auto chosen = AtomInteraction::network(nodeCount, candidates);
    std::vector<int> degree(nodeCount, 0);
    for (int e : chosen) {
        degree[candidates[e].a]++;
        degree[candidates[e].b]++;
    }
    for (int e : chosen) {
        int a = candidates[e].a, b = candidates[e].b;
        links.insert(links.end(), {nodes[a * 4], nodes[a * 4 + 1], nodes[b * 4], nodes[b * 4 + 1]});
        edges.insert(edges.end(), {float(a), float(b), strength, mergeAge});
        dynamicData.insert(dynamicData.end(), dynamics, dynamics + 4);
        auto flow = AtomInteraction::exchange(mergeAge, strength, moving);
        float radius = std::min(nodes[a * 4 + 2], nodes[b * 4 + 2]);
        float area = radius * radius / std::max(degree[a], degree[b]);
        effects[a * 4] += float(flow.a) * area / (nodes[a * 4 + 2] * nodes[a * 4 + 2]);
        effects[b * 4] += float(flow.b) * area / (nodes[b * 4 + 2] * nodes[b * 4 + 2]);
        exchangeData.insert(exchangeData.end(), {float(flow.position), float(flow.bridge) * area,
                                                 mergeAge, moving ? 1.f : 0.f});
    }
    glUniform1i(loc("nodeCount"), nodeCount);
    glUniform4fv(loc("nodes[0]"), nodeCount, nodes.data());
    glUniform4fv(loc("areas[0]"), nodeCount, areas.data());
    glUniform4fv(loc("drops[0]"), drops.size() / 4, drops.data());
    glUniform4fv(loc("effects[0]"), nodeCount, effects.data());
    glUniform4fv(loc("pulls[0]"), nodeCount, pullData.data());
    glUniform1i(loc("edgeCount"), edges.size() / 4);
    if (!edges.empty()) {
        glUniform4fv(loc("edges[0]"), edges.size() / 4, edges.data());
        glUniform4fv(loc("links[0]"), links.size() / 4, links.data());
        glUniform4fv(loc("dynamics[0]"), dynamicData.size() / 4, dynamicData.data());
        glUniform4fv(loc("exchanges[0]"), exchangeData.size() / 4, exchangeData.data());
    }
    // Read live semantic colors from stdin. No reference colors in the preview.
    float colors[15];
    for (float& c : colors)
        if (std::scanf("%f", &c) != 1)
            return 5;
    glUniform3fv(loc("palette[0]"), 5, colors);
    std::vector<float> dyes(std::max(2, nodeCount) * 4, 0);
    // Optional explicit pigments for visual verification, following the palette.
    for (float& value : dyes)
        if (std::scanf("%f", &value) != 1) {
            value = 0;
        }
    if (multi) {
        std::vector<AtomInteraction::Pigment> base;
        for (int i = 0; i < nodeCount; i++) {
            AtomInteraction::Pigment color{};
            for (int c = 0; c < 3; c++) {
                double v = dyes[i * 4 + c];
                color[c] = v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4);
            }
            base.push_back(color);
        }
        auto state = base;
        std::vector<AtomInteraction::ColorLink> colorLinks;
        for (int e : chosen)
            colorLinks.push_back({candidates[e].a, candidates[e].b, strength * .55});
        for (int step = 0; step < int(option("ATOM_PREVIEW_BLEND", 0) * 50); step++)
            state = AtomInteraction::blendColors(base, state, colorLinks, .02, false);
        for (int i = 0; i < nodeCount; i++)
            for (int c = 0; c < 3; c++) {
                double v = state[i][c];
                dyes[i * 4 + c] =
                    float(v <= .0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - .055);
            }
    }
    glUniform4fv(loc("nodeColors[0]"), nodeCount, dyes.data());
    float diffusion = 0;
    if (std::scanf("%f", &diffusion) == 1) {
        effects[2] = diffusion;
        if (nodeCount > 1)
            effects[6] = diffusion;
        glUniform4fv(loc("effects[0]"), nodeCount, effects.data());
    }
    glViewport(0, 0, width, height);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    std::vector<unsigned char> pixels(width * height * 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    std::ofstream out(std::string(argv[1]) + ".rgba", std::ios::binary);
    out.write(reinterpret_cast<char*>(pixels.data()), pixels.size());
    if (!out)
        throw std::runtime_error("could not write RGBA output");
    return 0;
}

int main(int argc, char** argv) {
    try {
        return renderPreview(argc, argv);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "atom-preview: %s\n", error.what());
        return 1;
    }
}
