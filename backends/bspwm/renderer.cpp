#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xrender.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <json-c/json.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace {
struct Node {
    Window window{};
    std::string title;
    double x{}, y{}, w{}, h{}, cx{}, cy{}, radius{};
    double r{0.84}, g{0.48}, b{0.38};
};

std::string readText(const std::filesystem::path& path) {
    try {
        return std::filesystem::exists(path) ? std::string(
            std::istreambuf_iterator<char>(std::ifstream(path)), {}) : std::string{};
    } catch (...) {
        return {};
    }
}

json_object* readJson(const std::filesystem::path& path) {
    return json_object_from_file(path.c_str());
}

void parseHex(const char* text, double& r, double& g, double& b) {
    if (!text || std::strlen(text) != 7 || text[0] != '#') return;
    char* end = nullptr;
    const auto value = std::strtoul(text + 1, &end, 16);
    if (!end || *end) return;
    r = ((value >> 16) & 255) / 255.0;
    g = ((value >> 8) & 255) / 255.0;
    b = (value & 255) / 255.0;
}

void setColor(Node& node, const std::string& value,
              const std::map<std::string, std::array<double, 3>>& palette) {
    auto it = palette.find(value);
    if (it != palette.end()) {
        node.r = it->second[0]; node.g = it->second[1]; node.b = it->second[2];
    } else if (value.size() == 7 && value[0] == '#') {
        parseHex(value.c_str(), node.r, node.g, node.b);
    } else if (auto theme = palette.find("accent"); theme != palette.end()) {
        node.r = theme->second[0]; node.g = theme->second[1]; node.b = theme->second[2];
    }
}

std::vector<Node> collect(Display* display, Window root,
                          const std::map<std::string, std::string>& colors,
                          const std::map<std::string, std::array<double, 3>>& palette) {
    std::vector<Node> nodes;
    Window rootReturn{}, parent{};
    Window* children = nullptr;
    unsigned int count = 0;
    if (!XQueryTree(display, root, &rootReturn, &parent, &children, &count)) return nodes;
    for (unsigned int i = 0; i < count; ++i) {
        XWindowAttributes attr{};
        if (!XGetWindowAttributes(display, children[i], &attr) || attr.map_state != IsViewable)
            continue;
        char* name = nullptr;
        if (!XFetchName(display, children[i], &name) || !name) continue;
        std::string title(name);
        XFree(name);
        if (!title.starts_with("Atom:")) continue;
        int x = 0, y = 0;
        Window child{};
        XTranslateCoordinates(display, children[i], root, 0, 0, &x, &y, &child);
        Node node;
        node.window = children[i];
        node.title = title;
        node.x = x; node.y = y; node.w = attr.width; node.h = attr.height;
        node.cx = x + attr.width * 0.5;
        node.cy = y + attr.height * 0.5;
        node.radius = std::min(230.0, std::min(attr.width, attr.height) * 0.30);
        auto color = colors.find(title);
        setColor(node, color == colors.end() ? "theme" : color->second, palette);
        nodes.push_back(node);
    }
    if (children) XFree(children);
    return nodes;
}

void drawNode(cairo_t* cr, const Node& n, double phase) {
    const double wobble = 1.0 + 0.018 * std::sin(phase + n.cx * 0.004);
    const double radius = n.radius * wobble;
    cairo_pattern_t* gradient = cairo_pattern_create_radial(
        n.cx - radius * 0.12, n.cy - radius * 0.18, radius * 0.03,
        n.cx, n.cy, radius);
    cairo_pattern_add_color_stop_rgba(gradient, 0.0, n.r, n.g, n.b, 0.92);
    cairo_pattern_add_color_stop_rgba(gradient, 0.55, n.r, n.g, n.b, 0.82);
    cairo_pattern_add_color_stop_rgba(gradient, 0.82, n.r * 0.82, n.g * 0.82, n.b * 0.82, 0.55);
    cairo_pattern_add_color_stop_rgba(gradient, 1.0, n.r, n.g, n.b, 0.0);
    cairo_set_source(cr, gradient);
    cairo_arc(cr, n.cx, n.cy, radius, 0, 2 * M_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(gradient);
}

void drawBridge(cairo_t* cr, const Node& a, const Node& b, double phase) {
    const double dx = b.cx - a.cx, dy = b.cy - a.cy;
    const double distance = std::hypot(dx, dy);
    if (distance < 1 || distance > a.radius + b.radius + 150) return;
    const double reach = a.radius + b.radius + 150;
    const double strength = std::clamp(1.0 - distance / reach, 0.0, 1.0);
    const double bend = std::sin(phase + a.cx * 0.002 + b.cy * 0.002) * 24.0;
    const double nx = -dy / distance, ny = dx / distance;
    cairo_pattern_t* gradient = cairo_pattern_create_linear(a.cx, a.cy, b.cx, b.cy);
    cairo_pattern_add_color_stop_rgba(gradient, 0, a.r, a.g, a.b, 0.75 * strength);
    cairo_pattern_add_color_stop_rgba(gradient, 1, b.r, b.g, b.b, 0.75 * strength);
    cairo_set_source(cr, gradient);
    cairo_set_line_width(cr, std::max(12.0, std::min(a.radius, b.radius) * 0.48));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_move_to(cr, a.cx, a.cy);
    cairo_curve_to(cr, a.cx + dx / 3 + nx * bend, a.cy + dy / 3 + ny * bend,
                   a.cx + 2 * dx / 3 + nx * bend, a.cy + 2 * dy / 3 + ny * bend,
                   b.cx, b.cy);
    cairo_stroke(cr);
    cairo_pattern_destroy(gradient);
}
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "usage: atom-bspwm-renderer RUNTIME_DIR\n";
        return 2;
    }
    const std::filesystem::path runtime = argv[1];
    Display* display = XOpenDisplay(nullptr);
    if (!display) {
        std::cerr << "Atom bspwm: cannot open X display\n";
        return 1;
    }
    const int screen = DefaultScreen(display);
    const Window root = RootWindow(display, screen);
    const int width = DisplayWidth(display, screen);
    const int height = DisplayHeight(display, screen);

    XVisualInfo visualInfo{};
    XVisualInfo templateInfo{};
    templateInfo.screen = screen;
    templateInfo.depth = 32;
    templateInfo.class = TrueColor;
    int visualCount = 0;
    XVisualInfo* visuals = XGetVisualInfo(display, VisualScreenMask | VisualDepthMask |
                                          VisualClassMask, &templateInfo, &visualCount);
    Visual* visual = nullptr;
    for (int i = 0; visuals && i < visualCount; ++i) {
        XRenderPictFormat* format = XRenderFindVisualFormat(display, visuals[i].visual);
        if (format && format->type == PictTypeDirect && format->direct.alphaMask) {
            visualInfo = visuals[i];
            visual = visuals[i].visual;
            break;
        }
    }
    if (visuals) XFree(visuals);
    if (!visual) {
        std::cerr << "Atom bspwm: X server has no 32-bit ARGB visual\n";
        XCloseDisplay(display);
        return 1;
    }

    XSetWindowAttributes attributes{};
    attributes.colormap = XCreateColormap(display, root, visual, AllocNone);
    attributes.border_pixel = 0;
    attributes.background_pixel = 0;
    attributes.override_redirect = True;
    attributes.event_mask = ExposureMask | StructureNotifyMask;
    Window overlay = XCreateWindow(display, root, 0, 0, width, height, 0,
        visualInfo.depth, InputOutput, visual,
        CWColormap | CWBorderPixel | CWBackPixel | CWOverrideRedirect | CWEventMask,
        &attributes);
    XShapeCombineRectangles(display, overlay, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
    XMapRaised(display, overlay);
    XFlush(display);

    cairo_surface_t* surface = cairo_xlib_surface_create(display, overlay, visual, width, height);
    cairo_t* cr = cairo_create(surface);
    double phase = 0;

    while (true) {
        json_object* state = readJson(runtime / "compositor-state.json");
        json_object* tokens = state ? json_object_object_get(state, "tokens") : nullptr;
        json_object* nodeColors = state ? json_object_object_get(state, "nodeColors") : nullptr;
        json_object* paletteObject = state ? json_object_object_get(state, "palette") : nullptr;
        std::map<std::string, std::string> colors;
        std::map<std::string, std::array<double, 3>> palette;
        if (nodeColors && json_object_is_type(nodeColors, json_type_object)) {
            json_object_object_foreach(nodeColors, key, value) {
                if (json_object_is_type(value, json_type_string))
                    colors[key] = json_object_get_string(value);
            }
        }
        const char* roles[] = {"accent", "cool", "secondary"};
        for (const char* role : roles) {
            json_object* value = paletteObject ? json_object_object_get(paletteObject, role) : nullptr;
            if (value && json_object_is_type(value, json_type_string)) {
                double r=.84, g=.48, b=.38;
                parseHex(json_object_get_string(value), r, g, b);
                palette[role] = {r,g,b};
            }
        }
        if (palette.empty()) palette["accent"] = {0.84,0.48,0.38};
        auto nodes = collect(display, root, colors, palette);

        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
        for (size_t i = 0; i < nodes.size(); ++i)
            for (size_t j = i + 1; j < nodes.size(); ++j)
                drawBridge(cr, nodes[i], nodes[j], phase);
        for (const auto& node : nodes) drawNode(cr, node, phase);
        cairo_surface_flush(surface);
        XRaiseWindow(display, overlay);
        XFlush(display);
        if (state) json_object_put(state);

        if (!tokens || !json_object_is_type(tokens, json_type_array) ||
            json_object_array_length(tokens) == 0) {
            static int emptyFrames = 0;
            if (++emptyFrames > 120) break;
        } else {
            // reset the idle exit counter when a client is present
        }
        phase += 0.035;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    XDestroyWindow(display, overlay);
    XCloseDisplay(display);
    return 0;
}
