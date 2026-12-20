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

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <memory>
#include <vector>

using namespace std::chrono_literals;

namespace KWin
{
namespace
{
constexpr int PixelSize = 6;
constexpr float FieldCutoff = 1.0f;
constexpr float RimCutoff = 1.65f;

struct Node
{
    QString title;
    QRectF geometry;
    QPointF center;
    float radius = 0.0f;
    QColor color;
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
} // namespace

class AtomKWinEffect final : public Effect
{
public:
    AtomKWinEffect()
    {
        const KConfigGroup config(effects->config(), QStringLiteral("Effect-atom-kde"));
        m_runtimePath = config.readEntry("RuntimePath", QString());
        readState();

        m_stateTimer.setInterval(100ms);
        connect(&m_stateTimer, &QTimer::timeout, this, [this] {
            readState();
        });
        m_stateTimer.start();

        m_frameTimer.setInterval(16ms);
        connect(&m_frameTimer, &QTimer::timeout, this, [this] {
            rebuildNodes();
            if (m_nodes.isEmpty() || m_reducedMotion)
                return;
            m_phase += 0.035f;
            effects->addRepaintFull();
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

        const int width = std::max(1, int(std::ceil(renderRect.width() / PixelSize)));
        const int height = std::max(1, int(std::ceil(renderRect.height() / PixelSize)));
        QImage field(width, height, QImage::Format_ARGB32_Premultiplied);
        field.fill(Qt::transparent);

        renderField(field, renderRect);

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
        matrix.translate(renderRect.x() * viewport.scale(),
                         renderRect.y() * viewport.scale());
        shader->setUniform(GLShader::Mat4Uniform::ModelViewProjectionMatrix, matrix);
        m_texture->render(QSizeF(renderRect.width() * viewport.scale(),
                                 renderRect.height() * viewport.scale()));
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
            effects->addRepaintFull();
    }

    void rebuildNodes()
    {
        QList<Node> next;
        const auto windows = effects->stackingOrder();
        for (EffectWindow *window : windows) {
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
            node.color = colorForValue(m_nodeColors.value(title).toString(QStringLiteral("theme")));
            const uint seed = qHash(title) % 100000U;
            node.seed = seed;
            next.push_back(std::move(node));
        }

        const bool changed = next.size() != m_nodes.size();
        m_nodes = std::move(next);
        if (changed)
            effects->addRepaintFull();
    }

    void renderField(QImage &image, const QRectF &renderRect) const
    {
        struct Bridge
        {
            qsizetype a = 0;
            qsizetype b = 0;
            float dx = 0.0f;
            float dy = 0.0f;
            float spanSquared = 0.0f;
            float strength = 0.0f;
            float radius = 0.0f;
        };

        std::vector<std::array<AtomLava::Drop, AtomLava::count>> nodeDrops;
        nodeDrops.reserve(size_t(m_nodes.size()));
        for (const Node &node : m_nodes) {
            nodeDrops.push_back(AtomLava::cluster(
                float(node.seed), m_phase,
                float(node.geometry.x()), float(node.geometry.y()),
                float(node.geometry.width()), float(node.geometry.height())));
        }

        std::vector<Bridge> bridges;
        for (qsizetype i = 0; i < m_nodes.size(); ++i) {
            for (qsizetype j = i + 1; j < m_nodes.size(); ++j) {
                const Node &a = m_nodes[i];
                const Node &b = m_nodes[j];
                const float dx = float(b.center.x() - a.center.x());
                const float dy = float(b.center.y() - a.center.y());
                const float spanSquared = dx * dx + dy * dy;
                if (spanSquared < 1.0f)
                    continue;
                const float span = std::sqrt(spanSquared);
                const float reach = float(a.radius + b.radius + 150.0);
                if (span >= reach)
                    continue;
                bridges.push_back({
                    i, j, dx, dy, spanSquared,
                    clamp01(1.0f - span / reach),
                    float(std::min(a.radius, b.radius))
                });
            }
        }

        const int width = image.width();
        const int height = image.height();

        for (int y = 0; y < height; ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            const float py = float(renderRect.y() + (y + 0.5) * PixelSize);

            for (int x = 0; x < width; ++x) {
                const float px = float(renderRect.x() + (x + 0.5) * PixelSize);
                float total = 0.0f;
                float red = 0.0f, green = 0.0f, blue = 0.0f;

                for (qsizetype ni = 0; ni < m_nodes.size(); ++ni) {
                    const Node &node = m_nodes[ni];
                    const float reach = float(node.radius * 1.55);
                    if (std::abs(px - float(node.center.x())) > reach ||
                        std::abs(py - float(node.center.y())) > reach)
                        continue;

                    for (const AtomLava::Drop &drop : nodeDrops[size_t(ni)]) {
                        const float dx = px - drop.x;
                        const float dy = py - drop.y;
                        const float value = potential(drop.r, dx * dx + dy * dy);
                        total += value;
                        red += float(node.color.redF()) * value;
                        green += float(node.color.greenF()) * value;
                        blue += float(node.color.blueF()) * value;
                    }
                }

                for (const Bridge &bridge : bridges) {
                    const Node &a = m_nodes[bridge.a];
                    const Node &b = m_nodes[bridge.b];
                    const float t = clamp01(((px - float(a.center.x())) * bridge.dx +
                                             (py - float(a.center.y())) * bridge.dy) /
                                            bridge.spanSquared);
                    const float nearestX = float(a.center.x()) + bridge.dx * t;
                    const float nearestY = float(a.center.y()) + bridge.dy * t;
                    const float perpX = px - nearestX;
                    const float perpY = py - nearestY;
                    const float neck = bridge.radius * (0.18f + 0.23f * bridge.strength) *
                                       (0.72f + 0.28f * std::abs(2.0f * t - 1.0f));
                    const float value = potential(neck, perpX * perpX + perpY * perpY + neck * neck * 0.08f);
                    total += value;
                    const QColor color = mixColor(a.color, b.color, t);
                    red += float(color.redF()) * value;
                    green += float(color.greenF()) * value;
                    blue += float(color.blueF()) * value;
                }

                if (total < FieldCutoff)
                    continue;

                const float inv = 1.0f / std::max(total, 0.001f);
                const float mixedR = red * inv;
                const float mixedG = green * inv;
                const float mixedB = blue * inv;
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
