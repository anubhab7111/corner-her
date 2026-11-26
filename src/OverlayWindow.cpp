#include "OverlayWindow.h"
#include "CharacterWidget.h"
#include "SpeechBubble.h"

#include <QApplication>
#include <QCursor>
#include <QFontInfo>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QScreen>
#include <QWindow>

#ifdef SAKSHI_HAVE_LAYERSHELL
#include <LayerShellQt/window.h>
#endif

Q_LOGGING_CATEGORY(lcOverlay, "sakshi.overlay")

namespace sakshi {

OverlayWindow::OverlayWindow(const Config &cfg, bool wantLayerShell, QWidget *parent)
    : QWidget(parent)
    , m_cfg(cfg)
{
    // Transparent, undecorated, never activated. The child widgets are "alien" (no native
    // window of their own), so the whole overlay is exactly one surface.
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_X11DoNotAcceptFocus);
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::NoDropShadowWindowHint;
    if (!wantLayerShell) // X11: override-redirect => no WM decorations, focus or taskbar entry
        flags |= Qt::Tool | Qt::WindowStaysOnTopHint | Qt::X11BypassWindowManagerHint;
    setWindowFlags(flags);
    setWindowTitle(QStringLiteral("sakshi"));

    m_char = new CharacterWidget(this);
    m_bubble = new SpeechBubble(this);
    m_bubble->hide();

#ifdef SAKSHI_HAVE_LAYERSHELL
    if (wantLayerShell) {
        // winId() creates the QWindow + QWaylandWindow now. The layer-shell role must be
        // attached before the first show(), when Qt would otherwise create an xdg_toplevel.
        winId();
        m_ls = LayerShellQt::Window::get(windowHandle());
        if (m_ls) {
            m_ls->setScope(QStringLiteral("sakshi")); // the layer "namespace" seen by layerrules / hyprctl layers
            m_ls->setLayer(LayerShellQt::Window::LayerOverlay); // above normal and fullscreen windows
            m_ls->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone); // never takes keyboard focus
            m_ls->setExclusiveZone(-1); // -1: ignore other panels' zones and don't reserve space ourselves
            m_ls->setActivateOnShow(false);
        }
    }
#endif
    if (wantLayerShell && !m_ls)
        qCWarning(lcOverlay) << "layer-shell requested but unavailable; using a plain window";

    m_slide.setStartValue(0);
    m_slide.setEndValue(0);
    connect(&m_slide, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) { applyOffset(v.toInt()); });
    connect(&m_slide, &QVariantAnimation::finished, this, &OverlayWindow::onSlideFinished);

    m_hold.setSingleShot(true);
    connect(&m_hold, &QTimer::timeout, this, &OverlayWindow::endLine);
    m_peekWait.setSingleShot(true);
    connect(&m_peekWait, &QTimer::timeout, this, [this] { // nobody came: slip back out of sight
        if (m_phase != Phase::Peeking)
            return;
        m_phase = Phase::SlidingOut;
        slide(hiddenOffset(), m_cfg.slideOutMs, QEasingCurve(QEasingCurve::InCubic));
    });
    connect(m_bubble, &SpeechBubble::typingFinished, this, [this] {
        if (m_phase != Phase::Talking)
            return;
        m_char->stopTalking(); // neutral/idle: the talk clip ends with the typing
        m_phase = Phase::Holding;
        m_hold.start(m_cfg.holdBaseMs + m_cfg.holdPerCharMs * m_bubble->graphemeCount());
    });
    connect(m_char, &CharacterWidget::clicked, this, &OverlayWindow::onCharacterClicked);
    connect(m_char, &CharacterWidget::hovered, this, &OverlayWindow::onCharacterHovered);
}

void OverlayWindow::setAssets(const CharacterAssets &a, const QString &emojiFont)
{
    m_assets = a;
    m_emojiFont = emojiFont.isEmpty() ? QStringLiteral("Noto Color Emoji") : emojiFont;
    if (m_phase == Phase::Hidden) {
        m_char->setAssets(m_assets);
    } else if (m_phase == Phase::Resting) { // e.g. a pack switch while docked
        m_char->setAssets(activeAssets());
        computeCharOnlyLayout();
        m_char->play(m_dozing ? QStringLiteral("sleepy") : QStringLiteral("idle"), false, false);
        applyInputMask();
    }
}

QSize OverlayWindow::characterBox() const
{
    return m_char->boxSize();
}

QString OverlayWindow::currentClip() const
{
    return m_char->currentClip();
}

void OverlayWindow::computeCharOnlyLayout()
{
    const QSize cs = m_char->boxSize();
    m_charRect = QRect(QPoint(0, 0), cs);
    m_bubbleRect = QRect();
    setFixedSize(cs);
    m_char->setGeometry(m_charRect);
}

void OverlayWindow::applyStyle()
{
    QFont f = QApplication::font();
    if (!m_cfg.fontFamily.isEmpty())
        f.setFamily(m_cfg.fontFamily);
    f.setPointSize(m_cfg.fontSize);
    // Text font first, then the colour emoji font: Qt falls back per glyph through the list.
    // The text family is first resolved to what fontconfig really picks (QFontInfo): if an
    // unknown/alias name stayed first, Qt would take even the space glyph from the emoji font.
    const QString textFamily = QFontInfo(f).family();
    f.setFamilies({textFamily, m_emojiFont});
    qCDebug(lcOverlay) << "bubble font" << f.families();
    m_bubble->setStyle(f, m_cfg.bubbleColor, m_cfg.bubbleBorder, m_cfg.textColor, m_cfg.bubbleMaxWidth, m_cfg.typeMs);
    m_bubble->setPixelStyle(m_cfg.bubbleStyle != QLatin1String("rounded"));
}

// Canonical layout is for the bottom-right corner (character in the corner, bubble above it and
// towards the screen centre); other corners mirror it.
void OverlayWindow::computeLayout(const QString &text)
{
    const QSize bs = m_bubble->prepare(text);
    const QSize cs = m_char->boxSize();
    const QPointF target = m_char->bubbleTarget();
    const int inset = int(cs.width() * 0.6); // how far the bubble reaches over the character box
    const int overlapY = 6;
    const int W = std::max(cs.width(), bs.width() + cs.width() - inset);
    const int H = bs.height() + cs.height() - overlapY;

    QRect charR(W - cs.width(), H - cs.height(), cs.width(), cs.height());
    QRect bubR(std::max(0, charR.left() + inset - bs.width()), 0, bs.width(), bs.height());
    const qreal lo = SpeechBubble::kRadius + 10, hi = bs.width() - SpeechBubble::kRadius - 10;
    qreal tip = std::clamp<qreal>(charR.left() + target.x() - bubR.left(), lo, hi);
    qreal base = std::clamp<qreal>(tip - 14, lo, hi);

    if (!isRight()) { // mirror horizontally
        charR.moveLeft(W - charR.right() - 1);
        bubR.moveLeft(W - bubR.right() - 1);
        tip = bs.width() - tip;
        base = bs.width() - base;
    }
    if (!isBottom()) { // mirror vertically: character on top, bubble below
        charR.moveTop(H - charR.bottom() - 1);
        bubR.moveTop(H - bubR.bottom() - 1);
    }
    m_charRect = charR;
    m_bubbleRect = bubR;
    setFixedSize(W, H);
    m_char->setGeometry(charR);
    m_bubble->setGeometry(bubR);
    m_bubble->setTail(isBottom(), base, tip);
}

void OverlayWindow::configureSurface()
{
#ifdef SAKSHI_HAVE_LAYERSHELL
    if (!m_ls)
        return;
    LayerShellQt::Window::Anchors anchors;
    anchors |= isRight() ? LayerShellQt::Window::AnchorRight : LayerShellQt::Window::AnchorLeft;
    anchors |= isBottom() ? LayerShellQt::Window::AnchorBottom : LayerShellQt::Window::AnchorTop;
    m_ls->setAnchors(anchors);
    // Output selection happens when the surface is created (i.e. at show()):
    // "focused" leaves it to the compositor, which picks the focused monitor.
    QScreen *fixed = nullptr;
    if (m_cfg.monitor != QLatin1String("focused"))
        for (QScreen *s : QGuiApplication::screens())
            if (s->name() == m_cfg.monitor)
                fixed = s;
    if (fixed) {
        m_ls->setWantsToBeOnActiveScreen(false);
        m_ls->setScreen(fixed);
    } else {
        m_ls->setWantsToBeOnActiveScreen(true);
    }
#endif
}

int OverlayWindow::hiddenOffset() const
{
    // One pixel column stays on screen: a surface that is entirely off-screen may never get a
    // frame callback, and Qt waits for one before committing the next slide step (see the
    // QT_WAYLAND_FRAME_CALLBACK_TIMEOUT note in main.cpp). The column is transparent, and she is
    // unmapped right after sliding out anyway.
    return -(horizontal() ? width() : height()) + 1;
}

int OverlayWindow::shownOffset() const
{
    return horizontal() ? m_cfg.edgeMarginX : m_cfg.edgeMarginY;
}

void OverlayWindow::applyOffset(int offset)
{
    m_offset = offset;
    const int mx = horizontal() ? offset : m_cfg.edgeMarginX;
    const int my = horizontal() ? m_cfg.edgeMarginY : offset;
#ifdef SAKSHI_HAVE_LAYERSHELL
    if (m_ls) {
        QMargins m;
        if (isRight()) m.setRight(mx); else m.setLeft(mx);
        if (isBottom()) m.setBottom(my); else m.setTop(my);
        m_ls->setMargins(m);
        // Margins are double-buffered protocol state: they take effect on the next
        // wl_surface.commit. Requesting a repaint makes Qt commit a new frame right away.
        update();
        return;
    }
#endif
    const QRect g = fallbackScreen()->geometry();
    const int x = isRight() ? g.x() + g.width() - mx - width() : g.x() + mx;
    const int y = isBottom() ? g.y() + g.height() - my - height() : g.y() + my;
    move(x, y);
}

QScreen *OverlayWindow::fallbackScreen() const
{
    if (m_cfg.monitor != QLatin1String("focused"))
        for (QScreen *s : QGuiApplication::screens())
            if (s->name() == m_cfg.monitor)
                return s;
    if (QScreen *s = QGuiApplication::screenAt(QCursor::pos())) // X11: "focused" ~ monitor under the pointer
        return s;
    return QGuiApplication::primaryScreen();
}

void OverlayWindow::applyInputMask()
{
    // Only the character receives clicks; everything else must fall through to the windows
    // below. NB: never pass an empty QRegion here - on Wayland that means "accept input everywhere".
    if (m_ls) {
        // Wayland: becomes the wl_surface input region. Her opaque pixels (not the whole box), so
        // clicks on the transparent parts of the 384 px box reach the windows below.
        const QRegion silhouette = m_char->opaqueRegion().translated(m_charRect.topLeft());
        windowHandle()->setMask(silhouette.isEmpty() ? QRegion(m_charRect) : silhouette);
    } else {
        setMask(QRegion(m_charRect).united(m_bubbleRect)); // X11 shape mask also clips drawing, so include the bubble
    }
}

void OverlayWindow::present(const Appearance &a)
{
    if (busy())
        return;
    if (m_phase == Phase::Resting) { // docked: the line attaches to her where she sits, no slide
        applyStyle();
        computeLayout(a.text); // the surface grows away from the corner; she keeps her place
        m_char->play(a.mood, /*talk=*/true, /*intro=*/false);
        applyOffset(shownOffset());
        applyInputMask();
        m_phase = Phase::Talking;
        m_bubble->show();
        m_bubble->startTyping();
        return;
    }
    m_phase = Phase::SlidingIn;
    m_char->setAssets(m_assets);
    m_char->setMirrored(!isRight() && m_cfg.mirrorOnLeft);
    applyStyle();
    computeLayout(a.text);
    m_char->play(a.mood, /*talk=*/true); // picks the variant / talk clip, which the input mask needs
    configureSurface();
    applyOffset(hiddenOffset());
    m_bubble->hide();
    applyInputMask();
    show();
    applyInputMask(); // the surface is (re)created on show(); set the region again to be safe

    QEasingCurve in(QEasingCurve::OutBack); // overshoots the target a little, then settles
    in.setOvershoot(m_cfg.overshoot);
    slide(shownOffset(), m_cfg.slideInMs, in);
}

void OverlayWindow::slide(int to, int ms, const QEasingCurve &curve)
{
    m_slide.stop();
    m_slide.setStartValue(m_offset);
    m_slide.setEndValue(to);
    m_slide.setDuration(ms);
    m_slide.setEasingCurve(curve);
    m_slide.start();
}

void OverlayWindow::onSlideFinished()
{
    if (m_phase == Phase::SlidingIn) {
        m_phase = Phase::Talking;
        m_bubble->show();
        m_bubble->startTyping();
    } else if (m_phase == Phase::SlidingOut) {
        finish();
    } else if (m_phase == Phase::Docking) {
        m_phase = Phase::Resting;
        emit finished(); // anything queued may now attach to her
    } else if (m_phase == Phase::PeekingIn) {
        m_phase = Phase::Peeking;
        m_peekWait.start(m_cfg.peekWaitS * 1000);
    }
}

void OverlayWindow::dismiss()
{
    if (m_phase == Phase::PeekingIn || m_phase == Phase::Peeking) {
        m_peekWait.stop();
        m_phase = Phase::SlidingOut;
        slide(hiddenOffset(), m_cfg.slideOutMs, QEasingCurve(QEasingCurve::InCubic));
    } else if (m_phase == Phase::Talking || m_phase == Phase::Holding) {
        endLine();
    } else if (m_phase == Phase::SlidingIn) {
        beginSlideOut();
    }
}

void OverlayWindow::onCharacterClicked()
{
    if (m_phase == Phase::Resting)
        emit restingClicked();
    else if (m_phase == Phase::PeekingIn || m_phase == Phase::Peeking)
        onCharacterHovered();
    else
        dismiss();
}

void OverlayWindow::onCharacterHovered()
{
    if (m_phase != Phase::PeekingIn && m_phase != Phase::Peeking)
        return;
    m_peekWait.stop();
    emit peekAccepted(); // the controller answers with continuePeek() (or dismiss())
}

void OverlayWindow::endLine()
{
    m_hold.stop();
    // Back to rest only if she is already the docked size; a full-size visit leaves first and
    // comes back docked (finish -> enterRest) instead of shrinking in place.
    const CharacterAssets d = m_assets.dockedVariant();
    if (m_docked && !m_suppressed && m_char->boxSize() == d.size * std::max(1, d.scale))
        returnToRest();
    else
        beginSlideOut();
}

void OverlayWindow::returnToRest()
{
    m_bubble->stop();
    m_bubble->hide();
    m_char->setAssets(activeAssets());
    computeCharOnlyLayout();
    m_char->play(m_dozing ? QStringLiteral("sleepy") : QStringLiteral("idle"), false, false);
    applyOffset(shownOffset());
    applyInputMask();
    m_phase = Phase::Resting;
    emit finished();
}

void OverlayWindow::enterRest()
{
    m_char->setAssets(activeAssets());
    m_char->setMirrored(!isRight() && m_cfg.mirrorOnLeft);
    computeCharOnlyLayout();
    m_char->play(m_dozing ? QStringLiteral("sleepy") : QStringLiteral("idle"), false, /*intro=*/!m_dozing);
    configureSurface();
    applyOffset(hiddenOffset());
    m_bubble->hide();
    applyInputMask();
    show();
    applyInputMask();
    m_phase = Phase::Docking;
    QEasingCurve in(QEasingCurve::OutBack);
    in.setOvershoot(m_cfg.overshoot);
    slide(shownOffset(), m_cfg.slideInMs, in);
}

void OverlayWindow::setDocked(bool on)
{
    if (m_docked == on)
        return;
    m_docked = on;
    if (on) {
        if (m_phase == Phase::Hidden && !m_suppressed)
            enterRest(); // otherwise: after the current line (finish -> enterRest)
        return;
    }
    if (m_suppressed) { // hidden for fullscreen already: just forget it
        m_suppressed = false;
        emit finished();
    } else if (m_phase == Phase::Resting || m_phase == Phase::Docking) {
        beginSlideOut();
    } // talking: endLine() sees !m_docked and slides out after the line
}

void OverlayWindow::setDozing(bool on)
{
    if (m_dozing == on)
        return;
    m_dozing = on;
    if (m_phase == Phase::Resting) // falling asleep quietly; waking up with a wave
        m_char->play(on ? QStringLiteral("sleepy") : QStringLiteral("idle"), false, /*intro=*/!on);
}

void OverlayWindow::setSuppressed(bool on)
{
    if (on == m_suppressed || (on && !m_docked))
        return;
    m_suppressed = on;
    if (on) { // gone at once, no slide: a fullscreen window just got focus
        m_slide.stop();
        m_hold.stop();
        m_peekWait.stop();
        m_bubble->stop();
        m_bubble->hide();
        m_char->stop();
        hide();
        m_phase = Phase::Hidden;
    } else if (m_docked && m_phase == Phase::Hidden) {
        enterRest(); // emits finished() once she is back at rest
    }
}

int OverlayWindow::peekOffset() const
{
    return shownOffset() - int((horizontal() ? width() : height()) * (1.0 - m_cfg.peekVisible));
}

void OverlayWindow::peek(const QString &mood)
{
    if (busy() || m_docked || m_phase != Phase::Hidden)
        return;
    m_char->setAssets(m_assets);
    m_char->setMirrored(!isRight() && m_cfg.mirrorOnLeft);
    computeCharOnlyLayout();
    m_char->play(mood, false, /*intro=*/false); // sneaking a look, no wave yet
    configureSurface();
    applyOffset(hiddenOffset());
    m_bubble->hide();
    applyInputMask();
    show();
    applyInputMask();
    m_phase = Phase::PeekingIn;
    slide(peekOffset(), m_cfg.slideInMs, QEasingCurve(QEasingCurve::OutCubic));
}

void OverlayWindow::continuePeek(const Appearance &a)
{
    if (m_phase != Phase::PeekingIn && m_phase != Phase::Peeking)
        return;
    m_peekWait.stop();
    applyStyle();
    computeLayout(a.text); // grows away from the corner edge, so her position doesn't jump
    m_char->play(a.mood, /*talk=*/true, /*intro=*/true);
    applyOffset(m_offset);
    applyInputMask();
    m_bubble->hide();
    m_phase = Phase::SlidingIn;
    QEasingCurve in(QEasingCurve::OutBack);
    in.setOvershoot(m_cfg.overshoot);
    slide(shownOffset(), m_cfg.slideInMs, in);
}

void OverlayWindow::beginSlideOut()
{
    m_hold.stop();
    m_bubble->stop();
    m_phase = Phase::SlidingOut;
    QEasingCurve out(QEasingCurve::InBack); // small wind-up before leaving
    out.setOvershoot(1.2);
    slide(hiddenOffset(), m_cfg.slideOutMs, out);
}

void OverlayWindow::finish()
{
    hide(); // unmap: no surface, no frame callbacks, no CPU while idle
    m_char->stop();
    m_bubble->stop();
    m_bubble->hide();
    m_phase = Phase::Hidden;
    if (m_docked && !m_suppressed) { // a full-size visit ended while docked: come back to rest
        enterRest();
        return;
    }
    emit finished();
}

} // namespace sakshi
