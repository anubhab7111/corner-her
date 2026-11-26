// The overlay surface that holds the character and the speech bubble.
//
// Wayland (Hyprland, sway, ...): a wlr-layer-shell surface on the Overlay layer, anchored to
// one screen corner. Wayland clients cannot position themselves, so the slide is done by
// animating the layer-shell *margin* of the anchored edge (negative = partly off-screen).
//
// X11 / XWayland fallback: a frameless, translucent, always-on-top, override-redirect window
// that we move() ourselves.
//
// Between appearances the window is hidden (unmapped), so it costs nothing while idle - unless
// she is docked: then she rests in the corner (smaller art set) and lines attach above her.
// Peeks slide her only partly out; hovering her brings her the rest of the way.
#pragma once

#include "Config.h"
#include "DialogueStore.h"

#include <QEasingCurve>
#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

namespace LayerShellQt {
class Window;
}

namespace sakshi {

class CharacterWidget;
class SpeechBubble;

class OverlayWindow : public QWidget
{
    Q_OBJECT
public:
    struct Appearance
    {
        QString text;
        QString mood;
    };

    OverlayWindow(const Config &cfg, bool wantLayerShell, QWidget *parent = nullptr);

    void setConfig(const Config &cfg) { m_cfg = cfg; }                // applied at the next appearance
    void setAssets(const CharacterAssets &a, const QString &emojiFont); // ditto
    bool usingLayerShell() const { return m_ls != nullptr; }
    // Presenting something (or hidden for fullscreen): new lines must wait. Resting docked is free.
    bool busy() const { return m_suppressed || (m_phase != Phase::Hidden && m_phase != Phase::Resting); }
    bool docked() const { return m_docked; }
    bool resting() const { return m_phase == Phase::Resting; }
    bool peeking() const { return m_phase == Phase::Peeking; }
    bool suppressed() const { return m_suppressed; }
    QSize characterBox() const;
    QString currentClip() const;

    void present(const Appearance &a); // a line: slides in, or (docked) attaches to the resting her
    void dismiss(); // slide out early (quit), or end a docked line

    void setDocked(bool on);     // on: slide in and stay; off: leave (after the current line)
    void setDozing(bool on);     // docked rest: sleepy while you're away, a wave when you're back
    void setSuppressed(bool on); // docked: hide at once while a fullscreen window is focused
    void peek(const QString &mood);              // slide partly out and wait for a hover
    void continuePeek(const Appearance &a);      // after peekAccepted(): come out with the line

signals:
    void finished();      // a line or peek is over (she may still be resting docked)
    void peekAccepted();  // hovered (or clicked) while peeking
    void restingClicked(); // clicked while resting docked

private:
    enum class Phase { Hidden, SlidingIn, Talking, Holding, SlidingOut, Docking, Resting, PeekingIn, Peeking };

    bool isRight() const { return m_cfg.corner.endsWith(QLatin1String("right")); }
    bool isBottom() const { return m_cfg.corner.startsWith(QLatin1String("bottom")); }
    bool horizontal() const { return m_cfg.slideAxis == QLatin1String("horizontal"); }

    void applyStyle();
    void computeLayout(const QString &text);
    void configureSurface();
    void applyOffset(int offset);
    int hiddenOffset() const;
    int shownOffset() const;
    void slide(int to, int ms, const QEasingCurve &curve);
    void onSlideFinished();
    void beginSlideOut();
    void finish();
    void endLine();
    void enterRest();
    void returnToRest();
    void computeCharOnlyLayout();
    void onCharacterClicked();
    void onCharacterHovered();
    int peekOffset() const;
    CharacterAssets activeAssets() const { return m_docked ? m_assets.dockedVariant() : m_assets; }
    void applyInputMask();
    QScreen *fallbackScreen() const;

    Config m_cfg;
    CharacterAssets m_assets;
    QString m_emojiFont = QStringLiteral("Noto Color Emoji");
    LayerShellQt::Window *m_ls = nullptr;
    CharacterWidget *m_char = nullptr;
    SpeechBubble *m_bubble = nullptr;
    QVariantAnimation m_slide;
    QTimer m_hold;
    QTimer m_peekWait;
    bool m_docked = false, m_dozing = false, m_suppressed = false;
    Phase m_phase = Phase::Hidden;
    QRect m_charRect, m_bubbleRect;
    int m_offset = 0;
};

} // namespace sakshi
