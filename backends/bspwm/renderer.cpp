#include "../../atom/lava.hpp"

#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xrender.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <json-c/json.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <map>
#include <numeric>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace {
constexpr int PixelSize = 7;
constexpr double MagnetRange = 420.0;
constexpr double ConnectionRange = 260.0;
constexpr float FieldCutoff = 1.0f;
constexpr float RimCutoff = 1.65f;

struct Rect {
    double x{}, y{}, w{}, h{};
    double left() const { return x; }
    double right() const { return x + w; }
    double top() const { return y; }
    double bottom() const { return y + h; }
    double cx() const { return x + w * .5; }
    double cy() const { return y + h * .5; }
    bool contains(double px, double py) const {
        return px >= left() && px < right() && py >= top() && py < bottom();
    }
};

struct Color {
    float r{.42f}, g{.33f}, b{.65f};
};

struct Occluder {
    Rect geometry;
};

struct Node {
    Window window{};
    std::string title;
    Rect geometry;
    double cx{}, cy{}, radius{};
    Color baseColor, color;
    int stackingIndex{};
    float stretchX{1.f}, stretchY{1.f};
    float seed{};
    std::array<AtomLava::Drop, AtomLava::count> drops{};
    std::vector<Occluder> occluders;
};

struct EdgePair {
    double ax{}, ay{}, bx{}, by{}, distance{};
};

struct Bridge {
    size_t a{}, b{};
    double ax{}, ay{}, dx{}, dy{}, spanSquared{};
    float strength{}, radius{};
    std::vector<Occluder> occluders;
};

struct Accumulation {
    float total{}, red{}, green{}, blue{};
};

json_object* readJson(const std::filesystem::path& path) {
    if (!std::filesystem::exists(path)) return nullptr;
    return json_object_from_file(path.c_str());
}

Color parseHex(const char* text, Color fallback = {}) {
    if (!text || std::strlen(text) != 7 || text[0] != '#') return fallback;
    char* end = nullptr;
    const auto value = std::strtoul(text + 1, &end, 16);
    if (!end || *end) return fallback;
    return {
        float((value >> 16) & 255) / 255.f,
        float((value >> 8) & 255) / 255.f,
        float(value & 255) / 255.f
    };
}

Color mixColor(const Color& a, const Color& b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return {
        a.r * (1.f - t) + b.r * t,
        a.g * (1.f - t) + b.g * t,
        a.b * (1.f - t) + b.b * t
    };
}

float potential(float radius, float distanceSquared) {
    return radius * radius / std::max(distanceSquared, 1.f);
}

bool startsWithAtom(const std::string& title) {
    return title.rfind("Atom:", 0) == 0;
}

EdgePair closestEdges(const Rect& a, const Rect& b) {
    const double overlapLeft = std::max(a.left(), b.left());
    const double overlapRight = std::min(a.right(), b.right());
    const double overlapTop = std::max(a.top(), b.top());
    const double overlapBottom = std::min(a.bottom(), b.bottom());
    const bool overlapX = overlapLeft <= overlapRight;
    const bool overlapY = overlapTop <= overlapBottom;
    double ax{}, ay{}, bx{}, by{};

    if (overlapX && overlapY) {
        if (std::abs(a.cx() - b.cx()) >= std::abs(a.cy() - b.cy())) {
            ax = a.cx() <= b.cx() ? a.right() : a.left();
            bx = a.cx() <= b.cx() ? b.left() : b.right();
            ay = by = (overlapTop + overlapBottom) * .5;
        } else {
            ay = a.cy() <= b.cy() ? a.bottom() : a.top();
            by = a.cy() <= b.cy() ? b.top() : b.bottom();
            ax = bx = (overlapLeft + overlapRight) * .5;
        }
    } else {
        if (b.left() > a.right()) { ax = a.right(); bx = b.left(); }
        else if (a.left() > b.right()) { ax = a.left(); bx = b.right(); }
        else {
            ax = bx = std::clamp((overlapLeft + overlapRight) * .5,
                                 std::max(a.left(), b.left()),
                                 std::min(a.right(), b.right()));
        }

        if (b.top() > a.bottom()) { ay = a.bottom(); by = b.top(); }
        else if (a.top() > b.bottom()) { ay = a.top(); by = b.bottom(); }
        else {
            ay = by = std::clamp((overlapTop + overlapBottom) * .5,
                                 std::max(a.top(), b.top()),
                                 std::min(a.bottom(), b.bottom()));
        }
    }
    return {ax, ay, bx, by, std::hypot(bx - ax, by - ay)};
}

bool isOccluded(const std::vector<Occluder>& occluders, double x, double y) {
    for (const auto& item : occluders)
        if (item.geometry.contains(x, y)) return true;
    return false;
}

std::vector<Node> collect(Display* display, Window root, Window overlay,
                          const std::unordered_set<std::string>& tokens,
                          const std::map<std::string, Color>& nodeColors,
                          const std::map<std::string, Color>& palette) {
    std::vector<Node> nodes;
    Window rootReturn{}, parent{};
    Window* children = nullptr;
    unsigned int count = 0;
    if (!XQueryTree(display, root, &rootReturn, &parent, &children, &count))
        return nodes;

    struct StackedWindow {
        Window id{};
        Rect geometry;
        std::string title;
        bool mapped{};
    };
    std::vector<StackedWindow> stack;
    stack.reserve(count);

    for (unsigned int i = 0; i < count; ++i) {
        const Window id = children[i];
        if (id == overlay) continue;
        XWindowAttributes attr{};
        if (!XGetWindowAttributes(display, id, &attr) || attr.map_state != IsViewable)
            continue;
        int x = 0, y = 0;
        Window child{};
        XTranslateCoordinates(display, id, root, 0, 0, &x, &y, &child);
        char* name = nullptr;
        std::string title;
        if (XFetchName(display, id, &name) && name) {
            title = name;
            XFree(name);
        }
        stack.push_back({id, {double(x), double(y), double(attr.width), double(attr.height)},
                         std::move(title), true});
    }
    if (children) XFree(children);

    for (size_t wi = 0; wi < stack.size(); ++wi) {
        const auto& item = stack[wi];
        if (!startsWithAtom(item.title) || !tokens.contains(item.title) ||
            item.geometry.w < 80 || item.geometry.h < 80)
            continue;

        Node node;
        node.window = item.id;
        node.title = item.title;
        node.geometry = item.geometry;
        node.cx = item.geometry.cx();
        node.cy = item.geometry.cy();
        node.radius = std::min(230.0, std::min(item.geometry.w, item.geometry.h) * .30);
        node.stackingIndex = int(wi);
        node.seed = float(std::hash<std::string>{}(node.title) % 100000U);
        const auto color = nodeColors.find(node.title);
        if (color == nodeColors.end()) {
            auto accent = palette.find("accent");
            node.baseColor = accent == palette.end() ? Color{} : accent->second;
        } else {
            node.baseColor = color->second;
        }
        node.color = node.baseColor;
        nodes.push_back(std::move(node));
    }

    // The overlay is raised above the scene, so explicitly subtract windows
    // stacked above each source terminal. Other Atom terminals remain part of
    // the same liquid field and must not cut its connecting strands.
    for (Node& node : nodes) {
        for (size_t wi = size_t(node.stackingIndex + 1); wi < stack.size(); ++wi) {
            const auto& above = stack[wi];
            if (startsWithAtom(above.title) && tokens.contains(above.title))
                continue;
            node.occluders.push_back({above.geometry});
        }
    }
    return nodes;
}

void parseColors(json_object* object, std::map<std::string, Color>& output,
                 const std::map<std::string, Color>& palette, bool rolesAllowed) {
    if (!object || !json_object_is_type(object, json_type_object)) return;
    json_object_object_foreach(object, key, value) {
        if (!json_object_is_type(value, json_type_string)) continue;
        const std::string text = json_object_get_string(value);
        auto role = rolesAllowed ? palette.find(text) : palette.end();
        output[key] = role != palette.end() ? role->second : parseHex(text.c_str());
    }
}

std::vector<Bridge> makeBridges(const std::vector<Node>& nodes) {
    std::vector<Bridge> bridges;
    for (size_t i = 0; i < nodes.size(); ++i) {
        for (size_t j = i + 1; j < nodes.size(); ++j) {
            const auto edges = closestEdges(nodes[i].geometry, nodes[j].geometry);
            const double dx = edges.bx - edges.ax, dy = edges.by - edges.ay;
            const double spanSquared = dx * dx + dy * dy;
            if (spanSquared < 1.0 || edges.distance >= ConnectionRange) continue;

            Bridge bridge;
            bridge.a = i; bridge.b = j;
            bridge.ax = edges.ax; bridge.ay = edges.ay;
            bridge.dx = dx; bridge.dy = dy;
            bridge.spanSquared = spanSquared;
            bridge.strength = float(std::clamp(1.0 - edges.distance / ConnectionRange, 0.0, 1.0));
            bridge.radius = float(std::min(nodes[i].radius, nodes[j].radius));
            // A bridge is clipped by ordinary windows above the lower terminal.
            for (const auto& occluder : nodes[i].occluders)
                bridge.occluders.push_back(occluder);
            for (const auto& occluder : nodes[j].occluders) {
                bool duplicate = false;
                for (const auto& existing : bridge.occluders) {
                    const auto& a = existing.geometry;
                    const auto& b = occluder.geometry;
                    if (a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h) {
                        duplicate = true; break;
                    }
                }
                if (!duplicate) bridge.occluders.push_back(occluder);
            }
            bridges.push_back(std::move(bridge));
        }
    }
    return bridges;
}

void updateGroups(std::vector<Node>& nodes,
                  std::map<std::string, Color>& displayedColors) {
    const size_t count = nodes.size();
    std::vector<size_t> parent(count);
    std::iota(parent.begin(), parent.end(), 0);
    auto rootOf = [&](size_t value) {
        while (parent[value] != value) {
            parent[value] = parent[parent[value]];
            value = parent[value];
        }
        return value;
    };

    std::vector<std::array<double, 2>> targets(count, {0.0, 0.0});
    std::vector<float> weights(count, 0.f);
    std::vector<int> left(count), right(count), up(count), down(count);

    for (size_t i = 0; i < count; ++i) {
        for (size_t j = i + 1; j < count; ++j) {
            const auto edges = closestEdges(nodes[i].geometry, nodes[j].geometry);
            const double gap = edges.distance;
            if (gap >= MagnetRange) continue;
            const double dx = edges.bx - edges.ax, dy = edges.by - edges.ay;
            const double length = std::max(gap, .5);
            const double magnet = std::clamp((MagnetRange - gap) /
                                             (MagnetRange - ConnectionRange), 0.0, 1.0);
            const double pull = magnet * magnet * (3.0 - 2.0 * magnet);
            const double ux = gap > .5 ? dx / length : 0.0;
            const double uy = gap > .5 ? dy / length : 0.0;
            const double txA = edges.ax - ux * nodes[i].radius * .36;
            const double tyA = edges.ay - uy * nodes[i].radius * .36;
            const double txB = edges.bx + ux * nodes[j].radius * .36;
            const double tyB = edges.by + uy * nodes[j].radius * .36;
            targets[i][0] += txA * pull; targets[i][1] += tyA * pull;
            targets[j][0] += txB * pull; targets[j][1] += tyB * pull;
            weights[i] += float(pull); weights[j] += float(pull);

            if (gap < ConnectionRange) {
                if (dx < -1) { left[i]++; right[j]++; }
                if (dx > 1) { right[i]++; left[j]++; }
                if (dy < -1) { up[i]++; down[j]++; }
                if (dy > 1) { down[i]++; up[j]++; }
                const size_t ri = rootOf(i), rj = rootOf(j);
                if (ri != rj) parent[rj] = ri;
            }
        }
    }

    for (size_t i = 0; i < count; ++i) {
        if (weights[i] > 0.f) {
            const double amount = std::clamp(double(weights[i]), 0.0, 1.0);
            const double tx = targets[i][0] / weights[i];
            const double ty = targets[i][1] / weights[i];
            nodes[i].cx = nodes[i].geometry.cx() * (1.0 - amount) + tx * amount;
            nodes[i].cy = nodes[i].geometry.cy() * (1.0 - amount) + ty * amount;
        }
        if (left[i] && right[i]) { nodes[i].stretchX = 1.42f; nodes[i].stretchY = .76f; }
        else if (up[i] && down[i]) { nodes[i].stretchX = .76f; nodes[i].stretchY = 1.42f; }
    }

    std::vector<std::array<int, 3>> sums(count, {0, 0, 0});
    std::vector<int> counts(count, 0);
    for (size_t i = 0; i < count; ++i) {
        const size_t root = rootOf(i);
        sums[root][0] += int(nodes[i].baseColor.r * 255.f);
        sums[root][1] += int(nodes[i].baseColor.g * 255.f);
        sums[root][2] += int(nodes[i].baseColor.b * 255.f);
        counts[root]++;
    }
    for (size_t i = 0; i < count; ++i) {
        const size_t root = rootOf(i);
        Color target = nodes[i].baseColor;
        if (counts[root] > 1) {
            target = {
                float(sums[root][0]) / (counts[root] * 255.f),
                float(sums[root][1]) / (counts[root] * 255.f),
                float(sums[root][2]) / (counts[root] * 255.f)
            };
        }
        auto it = displayedColors.find(nodes[i].title);
        const Color previous = it == displayedColors.end() ? nodes[i].baseColor : it->second;
        nodes[i].color = mixColor(previous, target, .025f);
        displayedColors[nodes[i].title] = nodes[i].color;
    }
}

Rect fieldBounds(const std::vector<Node>& nodes, const std::vector<Bridge>& bridges) {
    bool first = true;
    Rect bounds{};
    auto include = [&](const Rect& area) {
        if (first) { bounds = area; first = false; return; }
        const double left = std::min(bounds.left(), area.left());
        const double top = std::min(bounds.top(), area.top());
        const double right = std::max(bounds.right(), area.right());
        const double bottom = std::max(bounds.bottom(), area.bottom());
        bounds = {left, top, right - left, bottom - top};
    };
    for (const auto& node : nodes) {
        const double reach = node.radius * 1.85;
        include({node.cx - reach, node.cy - reach, reach * 2, reach * 2});
    }
    for (const auto& bridge : bridges) {
        const double reach = std::min(nodes[bridge.a].radius, nodes[bridge.b].radius) * .5 + PixelSize * 2;
        include({std::min(bridge.ax, bridge.ax + bridge.dx) - reach,
                 std::min(bridge.ay, bridge.ay + bridge.dy) - reach,
                 std::abs(bridge.dx) + reach * 2,
                 std::abs(bridge.dy) + reach * 2});
    }
    return bounds;
}

void updateDrops(std::vector<Node>& nodes, float phase) {
    for (auto& node : nodes) {
        node.drops = AtomLava::cluster(node.seed, phase,
            float(node.geometry.x), float(node.geometry.y),
            float(node.geometry.w), float(node.geometry.h));
        const double originalX = node.geometry.cx();
        const double originalY = node.geometry.cy();
        for (auto& drop : node.drops) {
            drop.x = float(node.cx + (drop.x - originalX) * node.stretchX);
            drop.y = float(node.cy + (drop.y - originalY) * node.stretchY);
        }
    }
}

void renderField(Display* display, Window overlay, int screenWidth, int screenHeight,
                 cairo_t* cr, const std::vector<Node>& nodes,
                 const std::vector<Bridge>& bridges, const Rect& bounds) {
    if (nodes.empty() || bounds.w <= 0 || bounds.h <= 0) return;
    const int width = std::max(1, int(std::ceil(bounds.w / PixelSize)));
    const int height = std::max(1, int(std::ceil(bounds.h / PixelSize)));
    std::vector<Accumulation> accum(size_t(width) * size_t(height));

    auto pixelRange = [&](double left, double top, double right, double bottom) {
        const int x0 = std::clamp(int(std::floor((left - bounds.x) / PixelSize)), 0, width - 1);
        const int y0 = std::clamp(int(std::floor((top - bounds.y) / PixelSize)), 0, height - 1);
        const int x1 = std::clamp(int(std::ceil((right - bounds.x) / PixelSize)), 0, width - 1);
        const int y1 = std::clamp(int(std::ceil((bottom - bounds.y) / PixelSize)), 0, height - 1);
        return std::array<int, 4>{x0, y0, x1, y1};
    };

    for (const auto& node : nodes) {
        const double reach = node.radius * 1.55;
        const auto range = pixelRange(node.cx - reach, node.cy - reach,
                                      node.cx + reach, node.cy + reach);
        for (int y = range[1]; y <= range[3]; ++y) {
            const float py = float(bounds.y + (y + .5) * PixelSize);
            for (int x = range[0]; x <= range[2]; ++x) {
                const float px = float(bounds.x + (x + .5) * PixelSize);
                if (isOccluded(node.occluders, px, py)) continue;
                auto& pixel = accum[size_t(y) * width + x];
                for (const auto& drop : node.drops) {
                    const float dx = px - drop.x, dy = py - drop.y;
                    const float value = potential(drop.r, dx * dx + dy * dy);
                    pixel.total += value;
                    pixel.red += node.color.r * value;
                    pixel.green += node.color.g * value;
                    pixel.blue += node.color.b * value;
                }
            }
        }
    }

    for (const auto& bridge : bridges) {
        const auto& a = nodes[bridge.a];
        const auto& b = nodes[bridge.b];
        const float reach = bridge.radius * .5f + PixelSize * 2;
        const auto range = pixelRange(
            std::min(bridge.ax, bridge.ax + bridge.dx) - reach,
            std::min(bridge.ay, bridge.ay + bridge.dy) - reach,
            std::max(bridge.ax, bridge.ax + bridge.dx) + reach,
            std::max(bridge.ay, bridge.ay + bridge.dy) + reach);
        for (int y = range[1]; y <= range[3]; ++y) {
            const float py = float(bounds.y + (y + .5) * PixelSize);
            for (int x = range[0]; x <= range[2]; ++x) {
                const float px = float(bounds.x + (x + .5) * PixelSize);
                if (isOccluded(bridge.occluders, px, py)) continue;
                const float t = std::clamp(float(((px - bridge.ax) * bridge.dx +
                    (py - bridge.ay) * bridge.dy) / bridge.spanSquared), 0.f, 1.f);
                const float nearestX = float(bridge.ax) + float(bridge.dx) * t;
                const float nearestY = float(bridge.ay) + float(bridge.dy) * t;
                const float perpX = px - nearestX, perpY = py - nearestY;
                const float neck = bridge.radius * (.18f + .23f * bridge.strength) *
                    (.72f + .28f * std::abs(2.f * t - 1.f));
                const float value = potential(neck, perpX * perpX + perpY * perpY + neck * neck * .08f);
                const Color color = mixColor(a.color, b.color, t);
                auto& pixel = accum[size_t(y) * width + x];
                pixel.total += value;
                pixel.red += color.r * value;
                pixel.green += color.g * value;
                pixel.blue += color.b * value;
            }
        }
    }

    std::vector<uint32_t> pixels(size_t(width) * height, 0);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto& pixel = accum[size_t(y) * width + x];
            if (pixel.total < FieldCutoff) continue;
            const float inv = 1.f / std::max(pixel.total, .001f);
            const float r = pixel.red * inv, g = pixel.green * inv, b = pixel.blue * inv;
            // Keep the selected terminal color saturated. KWin's path writes
            // fully opaque ARGB pixels; the old Cairo path also needs explicit
            // alpha rather than relying on the overlay's window background.
            const float shade = pixel.total < RimCutoff ? 1.f : .88f;
            const auto channel = [&](float value) {
                return uint32_t(std::clamp(value * shade, 0.f, 1.f) * 255.f);
            };
            const uint32_t red = channel(r);
            const uint32_t green = channel(g);
            const uint32_t blue = channel(b);
            pixels[size_t(y) * width + x] =
                (0xffu << 24) | (red << 16) | (green << 8) | blue;
        }
    }

    // Match KWin's visible field exactly: the X11 window shape follows the
    // non-transparent metaball pixels, not rectangular terminal/bridge bounds.
    std::vector<XRectangle> shape;
    for (int y = 0; y < height; ++y) {
        int x = 0;
        while (x < width) {
            while (x < width && pixels[size_t(y) * width + x] == 0) ++x;
            const int begin = x;
            while (x < width && pixels[size_t(y) * width + x] != 0) ++x;
            if (begin == x) continue;
            const int x0 = std::clamp(int(std::floor(bounds.x + begin * PixelSize)), 0, screenWidth);
            const int x1 = std::clamp(int(std::ceil(bounds.x + x * PixelSize)), 0, screenWidth);
            const int y0 = std::clamp(int(std::floor(bounds.y + y * PixelSize)), 0, screenHeight);
            const int y1 = std::clamp(int(std::ceil(bounds.y + (y + 1) * PixelSize)), 0, screenHeight);
            if (x1 <= x0 || y1 <= y0 || x0 > 32767 || y0 > 32767) continue;
            XRectangle rect{};
            rect.x = static_cast<short>(x0);
            rect.y = static_cast<short>(y0);
            rect.width = static_cast<unsigned short>(std::min(x1 - x0, 65535));
            rect.height = static_cast<unsigned short>(std::min(y1 - y0, 65535));
            shape.push_back(rect);
        }
    }
    XShapeCombineRectangles(display, overlay, ShapeBounding, 0, 0,
        shape.empty() ? nullptr : shape.data(), int(shape.size()), ShapeSet, Unsorted);

    cairo_surface_t* field = cairo_image_surface_create_for_data(
        reinterpret_cast<unsigned char*>(pixels.data()), CAIRO_FORMAT_ARGB32,
        width, height, width * int(sizeof(uint32_t)));
    cairo_surface_mark_dirty(field);
    cairo_save(cr);
    // SOURCE preserves the fully opaque ARGB pixels exactly. OVER could
    // compound with stale/transparent contents on some XRender compositors.
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, field, bounds.x, bounds.y);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(field);
}

bool compositorAvailable(Display* display, int screen) {
    const std::string selection = "_NET_WM_CM_S" + std::to_string(screen);
    return XGetSelectionOwner(display, XInternAtom(display, selection.c_str(), False)) != None;
}
} // namespace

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
    const int screenWidth = DisplayWidth(display, screen);
    const int screenHeight = DisplayHeight(display, screen);

    // Without an X11 compositor, a full-screen ARGB window is not transparent.
    // Refuse to map it rather than accidentally dimming or covering the desktop.
    for (int attempt = 0; attempt < 30 && !compositorAvailable(display, screen); ++attempt)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    if (!compositorAvailable(display, screen)) {
        std::cerr << "Atom bspwm: не найден X11-композитор (например, picom); "
                     "overlay не запущен, чтобы не затемнять рабочий стол\n";
        XCloseDisplay(display);
        return 1;
    }

    XVisualInfo visualInfo{};
    XVisualInfo templateInfo{};
    templateInfo.screen = screen;
    templateInfo.depth = 32;
    templateInfo.c_class = TrueColor;
    int visualCount = 0;
    XVisualInfo* visuals = XGetVisualInfo(display,
        VisualScreenMask | VisualDepthMask | VisualClassMask, &templateInfo, &visualCount);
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
    Window overlay = XCreateWindow(display, root, 0, 0, screenWidth, screenHeight, 0,
        visualInfo.depth, InputOutput, visual,
        CWColormap | CWBorderPixel | CWBackPixel | CWOverrideRedirect | CWEventMask,
        &attributes);

    // Identify the renderer as a dock-like overlay. Picom can then apply
    // its dock window-type policy instead of treating this passive surface
    // as an ordinary inactive application window.
    XClassHint classHint{};
    classHint.res_name = const_cast<char*>("atom-overlay");
    classHint.res_class = const_cast<char*>("Atom");
    XSetClassHint(display, overlay, &classHint);

    const Atom windowTypeAtom = XInternAtom(display, "_NET_WM_WINDOW_TYPE", False);
    const Atom dockTypeAtom = XInternAtom(display, "_NET_WM_WINDOW_TYPE_DOCK", False);
    XChangeProperty(display, overlay, windowTypeAtom, XA_ATOM, 32,
                    PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&dockTypeAtom), 1);

    // Keep the whole overlay at full opacity. Transparency is controlled only
    // by each pixel's ARGB alpha, so the unused desktop area remains clear.
    const Atom opacityAtom = XInternAtom(display, "_NET_WM_WINDOW_OPACITY", False);
    const unsigned long fullOpacity = 0xffffffffUL;
    XChangeProperty(display, overlay, opacityAtom, XA_CARDINAL, 32,
                    PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&fullOpacity), 1);

    XShapeCombineRectangles(display, overlay, ShapeInput, 0, 0, nullptr, 0, ShapeSet, Unsorted);
    XMapRaised(display, overlay);
    XFlush(display);

    cairo_surface_t* surface = cairo_xlib_surface_create(display, overlay, visual,
                                                         screenWidth, screenHeight);
    cairo_t* cr = cairo_create(surface);
    float phase = 0.f;
    int emptyFrames = 0;
    std::map<std::string, Color> displayedColors;

    while (true) {
        json_object* state = readJson(runtime / "compositor-state.json");
        json_object* tokensObject = state ? json_object_object_get(state, "tokens") : nullptr;
        json_object* nodeColorsObject = state ? json_object_object_get(state, "nodeColors") : nullptr;
        json_object* paletteObject = state ? json_object_object_get(state, "palette") : nullptr;
        std::unordered_set<std::string> tokens;
        if (tokensObject && json_object_is_type(tokensObject, json_type_array)) {
            const size_t length = json_object_array_length(tokensObject);
            for (size_t i = 0; i < length; ++i) {
                json_object* value = json_object_array_get_idx(tokensObject, i);
                if (value && json_object_is_type(value, json_type_string))
                    tokens.emplace(json_object_get_string(value));
            }
        }

        std::map<std::string, Color> palette;
        if (paletteObject && json_object_is_type(paletteObject, json_type_object)) {
            json_object_object_foreach(paletteObject, key, value) {
                if (json_object_is_type(value, json_type_string))
                    palette[key] = parseHex(json_object_get_string(value));
            }
        }
        if (!palette.contains("accent")) palette["accent"] = {.42f, .33f, .65f};
        if (!palette.contains("cool")) palette["cool"] = {.56f, .49f, .74f};
        if (!palette.contains("secondary")) palette["secondary"] = {.18f, .20f, .22f};

        std::map<std::string, Color> nodeColors;
        if (nodeColorsObject && json_object_is_type(nodeColorsObject, json_type_object)) {
            json_object_object_foreach(nodeColorsObject, key, value) {
                if (!json_object_is_type(value, json_type_string)) continue;
                const std::string name = json_object_get_string(value);
                auto role = palette.find(name);
                nodeColors[key] = role == palette.end() ? parseHex(name.c_str(), palette["accent"]) : role->second;
            }
        }

        const bool reducedMotion = state &&
            json_object_object_get(state, "reduced") &&
            json_object_get_boolean(json_object_object_get(state, "reduced"));
        auto nodes = collect(display, root, overlay, tokens, nodeColors, palette);
        updateGroups(nodes, displayedColors);
        updateDrops(nodes, phase);
        auto bridges = makeBridges(nodes);
        const Rect bounds = fieldBounds(nodes, bridges);

        // Clear only the overlay surface to transparent. The desktop itself is
        // never painted, darkened, or modified by this renderer.
        cairo_save(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
        cairo_paint(cr);
        cairo_restore(cr);
        renderField(display, overlay, screenWidth, screenHeight, cr, nodes, bridges, bounds);
        cairo_surface_flush(surface);

        // Keep the passive overlay above the scene; per-window occlusion is
        // applied while rasterizing each core and bridge.
        XRaiseWindow(display, overlay);
        XFlush(display);

        const bool hasTokens = !tokens.empty();
        if (state) json_object_put(state);
        if (!hasTokens) {
            if (++emptyFrames > 120) break;
            displayedColors.clear();
        } else {
            emptyFrames = 0;
        }
        if (!reducedMotion) phase += .035f;
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }

    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    XDestroyWindow(display, overlay);
    XCloseDisplay(display);
    return 0;
}
