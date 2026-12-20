/*
 * Atom native KWin 6 effect.
 * SPDX-License-Identifier: MIT
 */
#include "atom/lava.hpp"

#include <effect/effect.h>
#include <KConfigGroup>
#include <effect/effecthandler.h>
#include <effect/effectwindow.h>
#include <opengl/eglcontext.h>
#include <opengl/glutils.h>
#include <core/renderviewport.h>

#include <QColor>
#include <QHash>
#include <QRectF>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QSet>
#include <QRegion>
#include <QLineF>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <numeric>
#include <memory>
#include <vector>

using namespace std::chrono_literals;

namespace KWin
{
namespace
{
constexpr int PixelSize = 7;
constexpr qreal MagnetRange = 360.0;
constexpr qreal ConnectionRange = 260.0;
constexpr float FieldCutoff = 1.0f;
constexpr float RimCutoff = 1.65f;

struct Node
{
    QString title;
    QRectF geometry;
    QPointF center;
    float radius = 0.0f;
    QColor color;
    QColor baseColor;
    QRegion visibleRegion;
    int stackingIndex = 0;
    float stretchX = 1.0f;
    float stretchY = 1.0f;
    uint seed = 0;
};

struct BlendState
{
    GLboolean enabled = GL_FALSE;
    GLint srcRgb = GL_ONE, dstRgb = GL_ZERO, srcAlpha = GL_ONE, dstAlpha = GL_ZERO;
    GLint equationRgb = GL_FUNC_ADD, equationAlpha = GL_FUNC_ADD;

    BlendState()
    {
        enabled = glIsEnabled(GL_BLEND);
        glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb);
        glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
        glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcAlpha);
        glGetIntegerv(GL_BLEND_DST_ALPHA, &dstAlpha);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &equationRgb);
        glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equationAlpha);
    }

    ~BlendState()
    {
        glBlendFuncSeparate(srcRgb, dstRgb, srcAlpha, dstAlpha);
        glBlendEquationSeparate(equationRgb, equationAlpha);
        if (enabled)
            glEnable(GL_BLEND);
        else
            glDisable(GL_BLEND);
    }
};

float clamp01(float value)
{
    return std::clamp(value, 0.0f, 1.0f);
}

QColor mixColor(const QColor &a, const QColor &b, float t)
{
    t = clamp01(t);
    return QColor::fromRgbF(
        float(a.redF()) * (1.0f - t) + float(b.redF()) * t,
        float(a.greenF()) * (1.0f - t) + float(b.greenF()) * t,
        float(a.blueF()) * (1.0f - t) + float(b.blueF()) * t,
        1.0);
}

float potential(float radius, float distanceSquared)
{
    return (radius * radius) / std::max(distanceSquared, 1.0f);
}
struct EdgePair
{
    QPointF a;
    QPointF b;
    float distance = 0.0f;
};

// Return the nearest facing points on two window frames. Unlike projecting
// each window center independently, this remains stable for diagonal offsets
// and partially overlapping terminal windows.
EdgePair closestEdges(const QRectF &a, const QRectF &b)
{
    qreal ax = 0.0, ay = 0.0, bx = 0.0, by = 0.0;
    const qreal overlapLeft = std::max(a.left(), b.left());
    const qreal overlapRight = std::min(a.right(), b.right());
    const qreal overlapTop = std::max(a.top(), b.top());
    const qreal overlapBottom = std::min(a.bottom(), b.bottom());
    const bool overlapX = overlapLeft <= overlapRight;
    const bool overlapY = overlapTop <= overlapBottom;

    if (overlapX && overlapY) {
        // When frames overlap, use the axis with the larger center separation
        // and connect the facing edges instead of pulling toward window centers.
        if (std::abs(a.center().x() - b.center().x()) >=
            std::abs(a.center().y() - b.center().y())) {
            ax = a.center().x() <= b.center().x() ? a.right() : a.left();
            bx = a.center().x() <= b.center().x() ? b.left() : b.right();
            ay = by = (overlapTop + overlapBottom) * 0.5;
        } else {
            ay = a.center().y() <= b.center().y() ? a.bottom() : a.top();
            by = a.center().y() <= b.center().y() ? b.top() : b.bottom();
            ax = bx = (overlapLeft + overlapRight) * 0.5;
        }
    } else {
        if (b.left() > a.right()) {
            ax = a.right();
            bx = b.left();
        } else if (a.left() > b.right()) {
            ax = a.left();
            bx = b.right();
        } else {
            ax = bx = std::clamp((overlapLeft + overlapRight) * 0.5,
                                 std::max(a.left(), b.left()),
                                 std::min(a.right(), b.right()));
        }

        if (b.top() > a.bottom()) {
            ay = a.bottom();
            by = b.top();
        } else if (a.top() > b.bottom()) {
            ay = a.top();
            by = b.bottom();
        } else {
            ay = by = std::clamp((overlapTop + overlapBottom) * 0.5,
                                 std::max(a.top(), b.top()),
                                 std::min(a.bottom(), b.bottom()));
        }
    }

    const QPointF pa(ax, ay);
    const QPointF pb(bx, by);
    return {pa, pb, float(QLineF(pa, pb).length())};
}

} // namespace

class AtomKWinEffect final : public Effect
{
public:
    AtomKWinEffect()
    {
        const KConfigGroup config(effects->config(), QStringLiteral("Effect-atom-kde"));
        m_runtimePath = config.readEntry("RuntimePath", QString());
        readState();

        m_stateTimer.setInterval(250ms);
        connect(&m_stateTimer, &QTimer::timeout, this, [this] {
            readState();
        });
        m_stateTimer.start();

        m_frameTimer.setInterval(33ms);
        connect(&m_frameTimer, &QTimer::timeout, this, [this] {
            rebuildNodes();
            if (m_nodes.isEmpty() || m_reducedMotion)
                return;
            m_phase += 0.035f;
            effects->addRepaint(Region(QRegion(fieldBounds().toAlignedRect())));
        });
        m_frameTimer.start();
    }

    ~AtomKWinEffect() override
    {
        if (m_context)
            (void)m_context->makeCurrent();
    }

    bool isActive() const override
    {
        return !m_nodes.isEmpty();
    }

    void prePaintScreen(ScreenPrePaintData &data) override
    {
        effects->prePaintScreen(data);
    }

    bool paintScreen(const RenderTarget &renderTarget,
                     const RenderViewport &viewport,
                     int mask,
                     const Region &deviceRegion,
                     LogicalOutput *screen) override
    {
        if (!effects->paintScreen(renderTarget, viewport, mask, deviceRegion, screen))
            return false;

        if (m_nodes.isEmpty() || !screen)
            return true;

        const QRectF renderRect(
            viewport.renderRect().x(),
            viewport.renderRect().y(),
            viewport.renderRect().width(),
            viewport.renderRect().height());

        const QRectF fieldRect = fieldBounds().intersected(renderRect);
        if (fieldRect.isEmpty())
            return true;
        const int width = std::max(1, int(std::ceil(fieldRect.width() / PixelSize)));
        const int height = std::max(1, int(std::ceil(fieldRect.height() / PixelSize)));
        QImage field(width, height, QImage::Format_ARGB32_Premultiplied);
        field.fill(Qt::transparent);

        renderField(field, fieldRect);

        if (!m_context) {
            if (auto *context = EglContext::currentContext())
                m_context = context->shared_from_this();
        }
        if (!m_context)
            return true;

        m_texture = GLTexture::upload(field);
        if (!m_texture)
            return true;
        m_texture->setFilter(GL_NEAREST);
        m_texture->setWrapMode(GL_CLAMP_TO_EDGE);

        BlendState blendState;
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        auto shader = ShaderManager::instance()->pushShader(ShaderTrait::MapTexture);
        QMatrix4x4 matrix = viewport.projectionMatrix();
        matrix.translate(fieldRect.x() * viewport.scale(),
                         fieldRect.y() * viewport.scale());
        shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, matrix);
        m_texture->render(QSizeF(fieldRect.width() * viewport.scale(),
                                 fieldRect.height() * viewport.scale()));
        ShaderManager::instance()->popShader();
        return true;
    }

    void postPaintScreen() override
    {
        effects->postPaintScreen();
    }

private:
    QColor colorForValue(const QString &value) const
    {
        if (value == QStringLiteral("theme") || value.isEmpty())
            return m_palette.value(QStringLiteral("accent"), QColor("#8b70bd"));
        if (value == QStringLiteral("accent"))
            return m_palette.value(QStringLiteral("accent"), QColor("#8b70bd"));
        if (value == QStringLiteral("cool"))
            return m_palette.value(QStringLiteral("cool"), QColor("#a18bc7"));
        if (value == QStringLiteral("secondary"))
            return m_palette.value(QStringLiteral("secondary"), QColor("#55515f"));
        const QColor parsed(value);
        return parsed.isValid() ? parsed : m_palette.value(QStringLiteral("accent"), QColor("#8b70bd"));
    }

    void readState()
    {
        if (m_runtimePath.isEmpty())
            return;

        QFile file(m_runtimePath + QStringLiteral("/compositor-state.json"));
        if (!file.open(QIODevice::ReadOnly)) {
            if (!m_tokens.isEmpty() || !m_nodes.isEmpty()) {
                m_tokens.clear();
                m_nodeColors = QJsonObject();
                rebuildNodes();
            }
            return;
        }

        QJsonParseError error{};
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &error);
        if (error.error != QJsonParseError::NoError || !document.isObject())
            return;

        const QJsonObject state = document.object();
        QSet<QString> tokens;
        for (const QJsonValue &entry : state.value(QStringLiteral("tokens")).toArray()) {
            if (entry.isString())
                tokens.insert(entry.toString());
        }

        const QJsonObject colors = state.value(QStringLiteral("nodeColors")).toObject();
        const QJsonObject palette = state.value(QStringLiteral("palette")).toObject();
        for (auto it = palette.begin(); it != palette.end(); ++it) {
            if (it.value().isString()) {
                const QColor color(it.value().toString());
                if (color.isValid())
                    m_palette.insert(it.key(), color);
            }
        }

        m_reducedMotion = state.value(QStringLiteral("reduced")).toBool(false);
        m_tokens = std::move(tokens);
        m_nodeColors = colors;
        rebuildNodes();
        if (!m_nodes.isEmpty())
            effects->addRepaint(Region(QRegion(fieldBounds().toAlignedRect())));
    }

    void rebuildNodes()
    {
        QList<Node> next;
        const auto windows = effects->stackingOrder();
        for (int wi = 0; wi < windows.size(); ++wi) {
            EffectWindow *window = windows[wi];
            if (!window || window->isDeleted() || window->isHidden() ||
                window->isMinimized() || window->isDesktop() || window->isDock() ||
                !window->isOnCurrentDesktop() || window->opacity() < 0.01)
                continue;

            const QString title = window->caption();
            if (!title.startsWith(QStringLiteral("Atom:")) || !m_tokens.contains(title))
                continue;

            const auto frame = window->frameGeometry();
            const QRectF geometry(frame.x(), frame.y(), frame.width(), frame.height());
            if (geometry.width() < 80 || geometry.height() < 80)
                continue;

            Node node;
            node.title = title;
            node.geometry = geometry;
            node.center = geometry.center();
            node.radius = std::min(230.0, std::min(geometry.width(), geometry.height()) * 0.30);
            node.baseColor = colorForValue(m_nodeColors.value(title).toString(QStringLiteral("theme")));
            node.color = m_displayColors.value(title, node.baseColor);
            node.stackingIndex = wi;
            node.seed = qHash(title) % 100000U;
            next.push_back(std::move(node));
        }

        QVector<QPointF> pullTargets(next.size());
        QVector<float> pullWeights(next.size(), 0.0f);
        QVector<int> left(next.size(), 0), right(next.size(), 0);
        QVector<int> up(next.size(), 0), down(next.size(), 0);
        std::vector<int> parent(size_t(next.size()));
        std::iota(parent.begin(), parent.end(), 0);
        auto root = [&](int v) {
            while (parent[size_t(v)] != v) {
                parent[size_t(v)] = parent[size_t(parent[size_t(v)])];
                v = parent[size_t(v)];
            }
            return v;
        };

        // Closest frame-edge points drive the attraction, not terminal centers.
        for (int i = 0; i < next.size(); ++i) {
            for (int j = i + 1; j < next.size(); ++j) {
                const EdgePair edges = closestEdges(next[i].geometry, next[j].geometry);
                const QPointF delta = edges.b - edges.a;
                const float gap = edges.distance;
                if (gap >= MagnetRange)
                    continue;

                // Attraction reaches full strength by the time the frames enter
                // connection range. This moves the lava cores to their facing
                // frame edges instead of leaving them stranded near window centers.
                const float magnet = clamp01(
                    (float(MagnetRange) - gap) /
                    float(MagnetRange - ConnectionRange));
                const float pull = magnet * magnet * (3.0f - 2.0f * magnet);
                const QPointF direction = gap > 0.5f ? delta / gap : QPointF(0.0, 0.0);
                // Keep the lava cores comfortably inside their own terminal frames.
                const QPointF targetA = edges.a - direction * (next[i].radius * 1.15);
                const QPointF targetB = edges.b + direction * (next[j].radius * 1.15);
                pullTargets[i] += targetA * pull;
                pullTargets[j] += targetB * pull;
                pullWeights[i] += pull;
                pullWeights[j] += pull;

                if (gap < ConnectionRange) {
                    if (delta.x() < -1.0) left[i]++, right[j]++;
                    if (delta.x() > 1.0) right[i]++, left[j]++;
                    if (delta.y() < -1.0) up[i]++, down[j]++;
                    if (delta.y() > 1.0) down[i]++, up[j]++;

                    const int ri = root(i), rj = root(j);
                    if (ri != rj)
                        parent[size_t(rj)] = ri;
                }
            }
        }

        for (int i = 0; i < next.size(); ++i) {
            if (pullWeights[i] > 0.0f) {
                const QPointF target = pullTargets[i] / pullWeights[i];
                // Cap the displacement so a crowded group cannot drag a core outside its frame.
                const float amount = clamp01(pullWeights[i] * 0.72f);
                next[i].center = next[i].center * (1.0 - amount) + target * amount;
            }
            if (left[i] && right[i]) {
                next[i].stretchX = 1.42f;
                next[i].stretchY = 0.76f;
            } else if (up[i] && down[i]) {
                next[i].stretchX = 0.76f;
                next[i].stretchY = 1.42f;
            }
        }

        // Blend the full connected group. The cached color eases toward the
        // group average over successive frames, so the cores visibly mix.
        std::vector<std::array<int, 3>> sums(size_t(next.size()), std::array<int, 3>{0, 0, 0});
        std::vector<int> counts(size_t(next.size()), 0);
        for (int i = 0; i < next.size(); ++i) {
            const int r = root(i);
            sums[size_t(r)][0] += next[i].baseColor.red();
            sums[size_t(r)][1] += next[i].baseColor.green();
            sums[size_t(r)][2] += next[i].baseColor.blue();
            counts[size_t(r)]++;
        }
        for (int i = 0; i < next.size(); ++i) {
            const int r = root(i);
            QColor target = next[i].baseColor;
            if (counts[size_t(r)] > 1) {
                const auto &sum = sums[size_t(r)];
                // Every core in a connected component converges to the same
                // component-wide color. The per-frame easing makes the blend
                // visible across the whole mass, not just along each bridge.
                target = QColor(sum[0] / counts[size_t(r)],
                                sum[1] / counts[size_t(r)],
                                sum[2] / counts[size_t(r)]);
            }
            const QColor previous = m_displayColors.value(next[i].title, next[i].baseColor);
            // Slow component-wide color convergence for a more gradual liquid blend.
            next[i].color = mixColor(previous, target, 0.015f);
            m_displayColors.insert(next[i].title, next[i].color);
        }

        // The effect composites after the scene, so mask each core against
        // every window above its owning terminal in KWin's stacking order.
        for (Node &node : next) {
            const qreal reach = node.radius * 1.75;
            node.visibleRegion = QRegion(QRectF(node.center.x() - reach,
                                                node.center.y() - reach,
                                                reach * 2.0, reach * 2.0).toAlignedRect());
            for (int wi = node.stackingIndex + 1; wi < windows.size(); ++wi) {
                EffectWindow *above = windows[wi];
                if (!above || above->isDeleted() || above->isHidden() ||
                    above->isMinimized() || above->opacity() < 0.01)
                    continue;
                const auto aboveFrame = above->frameGeometry();
                node.visibleRegion -= QRegion(QRect(aboveFrame.x(), aboveFrame.y(),
                                                     aboveFrame.width(), aboveFrame.height()));
            }
        }

        bool changed = next.size() != m_nodes.size();
        if (!changed) {
            for (int i = 0; i < next.size(); ++i) {
                if (next[i].title != m_nodes[i].title ||
                    QLineF(next[i].center, m_nodes[i].center).length() > 1.0 ||
                    next[i].color != m_nodes[i].color) {
                    changed = true;
                    break;
                }
            }
        }
        const QRectF oldBounds = m_previousBounds;
        m_nodes = std::move(next);
        const QRectF newBounds = fieldBounds();
        if (changed) {
            QRegion damage(oldBounds.toAlignedRect());
            damage += newBounds.toAlignedRect();
            if (!damage.isEmpty())
                effects->addRepaint(Region(damage));
        }
        m_previousBounds = newBounds;
    }

    QRectF fieldBounds() const
    {
        QRectF bounds;
        bool first = true;
        for (const Node &node : m_nodes) {
            const qreal reach = node.radius * 1.85;
            const QRectF area(node.center.x() - reach, node.center.y() - reach,
                              reach * 2.0, reach * 2.0);
            bounds = first ? area : bounds.united(area);
            first = false;
        }
        // Include only bridges that are actually in magnetic range. This keeps
        // the uploaded texture tight while ensuring long edge-to-edge links
        // are not clipped at the ends.
        for (qsizetype i = 0; i < m_nodes.size(); ++i) {
            for (qsizetype j = i + 1; j < m_nodes.size(); ++j) {
                const Node &a = m_nodes[i];
                const Node &b = m_nodes[j];
                const EdgePair edges = closestEdges(a.geometry, b.geometry);
                const QPointF pa = edges.a;
                const QPointF pb = edges.b;
                if (edges.distance >= ConnectionRange)
                    continue;
                const qreal reach = std::min(a.radius, b.radius) * 0.50 + PixelSize * 2;
                const QRectF bridge(std::min(pa.x(), pb.x()) - reach,
                                    std::min(pa.y(), pb.y()) - reach,
                                    std::abs(pb.x() - pa.x()) + reach * 2,
                                    std::abs(pb.y() - pa.y()) + reach * 2);
                bounds = first ? bridge : bounds.united(bridge);
                first = false;
            }
        }
        return bounds;
    }

    void renderField(QImage &image, const QRectF &renderRect) const
    {
        struct Bridge
        {
            qsizetype a = 0;
            qsizetype b = 0;
            float startX = 0.0f;
            float startY = 0.0f;
            float dx = 0.0f;
            float dy = 0.0f;
            float spanSquared = 0.0f;
            float strength = 0.0f;
            float radius = 0.0f;
            QRegion visibleRegion;
        };

        std::vector<std::array<AtomLava::Drop, AtomLava::count>> nodeDrops;
        nodeDrops.reserve(size_t(m_nodes.size()));
        for (const Node &node : m_nodes) {
            auto drops = AtomLava::cluster(
                float(node.seed), m_phase,
                float(node.geometry.x()), float(node.geometry.y()),
                float(node.geometry.width()), float(node.geometry.height()));
            const QPointF originalCenter = node.geometry.center();
            for (auto &drop : drops) {
                drop.x = float(node.center.x()) + (drop.x - float(originalCenter.x())) * node.stretchX;
                drop.y = float(node.center.y()) + (drop.y - float(originalCenter.y())) * node.stretchY;
            }
            nodeDrops.push_back(std::move(drops));
        }

        std::vector<Bridge> bridges;
        const auto stacking = effects->stackingOrder();
        for (qsizetype i = 0; i < m_nodes.size(); ++i) {
            for (qsizetype j = i + 1; j < m_nodes.size(); ++j) {
                const Node &a = m_nodes[i];
                const Node &b = m_nodes[j];
                const EdgePair edges = closestEdges(a.geometry, b.geometry);
                const QPointF pa = edges.a;
                const QPointF pb = edges.b;
                const float dx = float(pb.x() - pa.x());
                const float dy = float(pb.y() - pa.y());
                const float spanSquared = dx * dx + dy * dy;
                if (spanSquared < 1.0f || edges.distance >= ConnectionRange)
                    continue;
                const float span = edges.distance;
                const qreal reach = std::min(a.radius, b.radius) * 0.50 + PixelSize * 2;
                QRegion visible(QRectF(std::min(pa.x(), pb.x()) - reach,
                                       std::min(pa.y(), pb.y()) - reach,
                                       std::abs(dx) + reach * 2, std::abs(dy) + reach * 2).toAlignedRect());
                const int lowerIndex = std::min(a.stackingIndex, b.stackingIndex);
                for (int wi = lowerIndex + 1; wi < stacking.size(); ++wi) {
                    EffectWindow *above = stacking[wi];
                    if (!above || above->isDeleted() || above->isHidden() ||
                        above->isMinimized() || above->opacity() < 0.01)
                        continue;

                    // Atom terminals participating in the lava network must not
                    // erase the bridge corridor. With three or more terminals,
                    // clipping against every higher Atom window cuts the strands
                    // at intermediate nodes and leaves isolated blobs.
                    const QString aboveTitle = above->caption();
                    if (aboveTitle.startsWith(QStringLiteral("Atom:")) &&
                        m_tokens.contains(aboveTitle))
                        continue;

                    const auto aboveFrame = above->frameGeometry();
                    visible -= QRegion(QRect(aboveFrame.x(), aboveFrame.y(),
                                             aboveFrame.width(), aboveFrame.height()));
                }
                bridges.push_back({
                    i, j, float(pa.x()), float(pa.y()), dx, dy, spanSquared,
                    clamp01(1.0f - span / float(ConnectionRange)),
                    float(std::min(a.radius, b.radius)), visible
                });
            }
        }

        const int width = image.width();
        const int height = image.height();
        struct Accumulation { float total = 0.0f, red = 0.0f, green = 0.0f, blue = 0.0f; };
        std::vector<Accumulation> accum(size_t(width) * size_t(height));

        auto pixelRange = [&](qreal left, qreal top, qreal right, qreal bottom) {
            const int x0 = std::clamp(int(std::floor((left - renderRect.x()) / PixelSize)), 0, width - 1);
            const int y0 = std::clamp(int(std::floor((top - renderRect.y()) / PixelSize)), 0, height - 1);
            const int x1 = std::clamp(int(std::ceil((right - renderRect.x()) / PixelSize)), 0, width - 1);
            const int y1 = std::clamp(int(std::ceil((bottom - renderRect.y()) / PixelSize)), 0, height - 1);
            return std::array<int, 4>{x0, y0, x1, y1};
        };

        // Rasterize each core only inside its own local bounds. The old renderer
        // tested every core and all of its drops for every pixel in the union of
        // every window; this scales badly as windows are spread across a screen.
        for (qsizetype ni = 0; ni < m_nodes.size(); ++ni) {
            const Node &node = m_nodes[ni];
            const float reach = float(node.radius * 1.55);
            const auto range = pixelRange(node.center.x() - reach, node.center.y() - reach,
                                          node.center.x() + reach, node.center.y() + reach);
            for (int y = range[1]; y <= range[3]; ++y) {
                const float py = float(renderRect.y() + (y + 0.5) * PixelSize);
                for (int x = range[0]; x <= range[2]; ++x) {
                    const float px = float(renderRect.x() + (x + 0.5) * PixelSize);
                    if (!node.visibleRegion.contains(QPoint(int(px), int(py))))
                        continue;
                    Accumulation &pixel = accum[size_t(y) * size_t(width) + size_t(x)];
                    for (const AtomLava::Drop &drop : nodeDrops[size_t(ni)]) {
                        const float dx = px - drop.x;
                        const float dy = py - drop.y;
                        const float value = potential(drop.r, dx * dx + dy * dy);
                        pixel.total += value;
                        pixel.red += float(node.color.redF()) * value;
                        pixel.green += float(node.color.greenF()) * value;
                        pixel.blue += float(node.color.blueF()) * value;
                    }
                }
            }
        }

        // Bridges are rasterized only in a thin corridor around their segment.
        for (const Bridge &bridge : bridges) {
            const Node &a = m_nodes[bridge.a];
            const Node &b = m_nodes[bridge.b];
            const float reach = bridge.radius * 0.50f + PixelSize * 2;
            const auto range = pixelRange(
                std::min(bridge.startX, bridge.startX + bridge.dx) - reach,
                std::min(bridge.startY, bridge.startY + bridge.dy) - reach,
                std::max(bridge.startX, bridge.startX + bridge.dx) + reach,
                std::max(bridge.startY, bridge.startY + bridge.dy) + reach);
            for (int y = range[1]; y <= range[3]; ++y) {
                const float py = float(renderRect.y() + (y + 0.5) * PixelSize);
                for (int x = range[0]; x <= range[2]; ++x) {
                    const float px = float(renderRect.x() + (x + 0.5) * PixelSize);
                    if (!bridge.visibleRegion.contains(QPoint(int(px), int(py))))
                        continue;
                    const float t = clamp01(((px - bridge.startX) * bridge.dx +
                                             (py - bridge.startY) * bridge.dy) /
                                            bridge.spanSquared);
                    const float nearestX = bridge.startX + bridge.dx * t;
                    const float nearestY = bridge.startY + bridge.dy * t;
                    const float perpX = px - nearestX;
                    const float perpY = py - nearestY;
                    const float neck = bridge.radius * (0.18f + 0.23f * bridge.strength) *
                                       (0.72f + 0.28f * std::abs(2.0f * t - 1.0f));
                    const float value = potential(neck, perpX * perpX + perpY * perpY + neck * neck * 0.08f);
                    Accumulation &pixel = accum[size_t(y) * size_t(width) + size_t(x)];
                    const QColor color = mixColor(a.color, b.color, t);
                    pixel.total += value;
                    pixel.red += float(color.redF()) * value;
                    pixel.green += float(color.greenF()) * value;
                    pixel.blue += float(color.blueF()) * value;
                }
            }
        }

        // Resolve the accumulated field once, keeping the same liquid shading.
        for (int y = 0; y < height; ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < width; ++x) {
                const Accumulation &pixel = accum[size_t(y) * size_t(width) + size_t(x)];
                const float total = pixel.total;
                if (total < FieldCutoff)
                    continue;

                const float inv = 1.0f / std::max(total, 0.001f);
                const float mixedR = pixel.red * inv;
                const float mixedG = pixel.green * inv;
                const float mixedB = pixel.blue * inv;
                const float luminance = 0.2126f * mixedR + 0.7152f * mixedG + 0.0722f * mixedB;
                const float tintR = (luminance + (mixedR - luminance) * 0.84f) * 0.92f;
                const float tintG = (luminance + (mixedG - luminance) * 0.84f) * 0.92f;
                const float tintB = (luminance + (mixedB - luminance) * 0.84f) * 0.92f;
                const float shade = total < RimCutoff ? 1.0f : 0.74f;
                const int r = int(clamp01(tintR * shade) * 255.0f);
                const int g = int(clamp01(tintG * shade) * 255.0f);
                const int b = int(clamp01(tintB * shade) * 255.0f);
                line[x] = qRgba(r, g, b, 255);
            }
        }
    }

    QString m_runtimePath;
    QSet<QString> m_tokens;
    QJsonObject m_nodeColors;
    QHash<QString, QColor> m_palette{
        {QStringLiteral("accent"), QColor("#8b70bd")},
        {QStringLiteral("cool"), QColor("#a18bc7")},
        {QStringLiteral("secondary"), QColor("#55515f")},
        {QStringLiteral("background"), QColor("#202326")},
        {QStringLiteral("foreground"), QColor("#fcfcfc")},
    };
    QList<Node> m_nodes;
    QHash<QString, QColor> m_displayColors;
    QRectF m_previousBounds;
    std::shared_ptr<EglContext> m_context;
    std::unique_ptr<GLTexture> m_texture;
    QTimer m_stateTimer;
    QTimer m_frameTimer;
    float m_phase = 0.0f;
    bool m_reducedMotion = false;
};

class AtomKWinEffectFactory final : public EffectPluginFactory
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID EffectPluginFactory_iid FILE "metadata.json")
    Q_INTERFACES(KPluginFactory)

public:
    Effect *createEffect() const override
    {
        return new AtomKWinEffect();
    }
};

} // namespace KWin

#include "atom_kwin_effect.moc"
