// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/windowdimming.h"

#include <utility>

#include <QApplication>
#include <QEvent>
#include <QPainter>
#include <QPropertyAnimation>
#include <QWidget>
#include <QWindow>

class DimmingOverlay final : public QWidget {
  Q_OBJECT
  Q_PROPERTY(qreal opacity READ opacity WRITE setOpacity)

  public:
    explicit DimmingOverlay(QWidget& window)
      : QWidget(&window), m_fade(this, "opacity", this) {
      setAttribute(Qt::WA_TransparentForMouseEvents);
      setGeometry(window.rect());
      window.installEventFilter(this);
      m_fade.setEasingCurve(QEasingCurve::OutCubic);
      connect(&m_fade, &QPropertyAnimation::finished, this, [this]() {
      if (m_opacity == 0) {
        hide();
      }
    });
    }

    void transition(const QColor& color, qreal target, int duration) {
      m_color = color;

      if (duration > 0 && m_fade.state() == QAbstractAnimation::Running && m_fade.endValue().toReal() == target) {
        return;
      }

      m_fade.stop();

      if (target > 0 && isHidden()) {
        show();
        raise();
      }

      if (duration == 0) {
        m_opacity = target;

        if (target == 0) {
          if (!isHidden()) {
            hide();
            parentWidget()->repaint();
          }
        }
        else {
          // The modal can paint before the parent's queued update.
          repaint();
        }

        return;
      }

      if (target == m_opacity) {
        if (target == 0) {
          hide();
        }

        return;
      }

      m_fade.setDuration(duration);
      m_fade.setStartValue(m_opacity);
      m_fade.setEndValue(target);
      m_fade.start();
    }

  protected:
    void paintEvent(QPaintEvent*) override {
      QColor shade = m_color;
      shade.setAlphaF(m_opacity);
      QPainter(this).fillRect(rect(), shade);
    }

    bool eventFilter(QObject*, QEvent* event) override {
      if (event->type() == QEvent::Resize) {
        setGeometry(parentWidget()->rect());
      }
      else if (event->type() == QEvent::ChildPolished) {
        raise();
      }

      return false;
    }

  private:
    qreal opacity() const {
      return m_opacity;
    }

    void setOpacity(qreal opacity) {
      m_opacity = opacity;
      update();
    }

    QPropertyAnimation m_fade;
    QColor m_color;
    qreal m_opacity = 0;
};

WindowDimming::Request::Request(WindowDimming* dimming, QWidget* parent, Opening opening)
  : m_dimming(dimming), m_window(parent == nullptr ? QApplication::activeWindow() : parent->window()) {
  if (m_dimming && m_window) {
    auto& state = m_dimming->stateFor(*m_window);
    ++state.requests;
    const int duration = opening == Opening::Immediate ? 0 : m_dimming->m_options.fadeDuration;
    m_dimming->updateOverlay(*m_window, state, duration);
  }
}

WindowDimming::Request::~Request() {
  if (m_dimming && m_window) {
    auto& state = m_dimming->stateFor(*m_window);
    --state.requests;
    m_dimming->updateOverlay(*m_window, state, m_dimming->m_options.fadeDuration);
  }
}

WindowDimming::WindowDimming(QApplication& application, Options options) {
  setOptions(std::move(options));
  application.installEventFilter(this);
}

WindowDimming::~WindowDimming() {
  for (const auto& state : std::as_const(m_windows)) {
    delete state.overlay.data();
  }
}

void WindowDimming::setOptions(Options options) {
  m_options = std::move(options);

  if (!m_options.color.isValid()) {
    m_options.color = Qt::black;
  }

  m_options.opacity = qBound(0, m_options.opacity, 100);
  m_options.fadeDuration = qBound(0, m_options.fadeDuration, 1000);

  for (auto window = m_windows.begin(); window != m_windows.end(); ++window) {
    updateOverlay(*window.key(), window.value(), 0);
  }
}

bool WindowDimming::eventFilter(QObject* watched, QEvent* event) {
  const auto type = event->type();

  if (type != QEvent::WindowBlocked && type != QEvent::WindowUnblocked) {
    return false;
  }

  const auto* handle = qobject_cast<QWindow*>(watched);

  if (handle == nullptr || !handle->isTopLevel()) {
    return false;
  }

  for (auto* window : QApplication::topLevelWidgets()) {
    if (window->windowHandle() == handle) {
      auto& state = stateFor(*window);
      state.blocked = type == QEvent::WindowBlocked;
      updateOverlay(*window, state, m_options.fadeDuration);
      break;
    }
  }

  return false;
}

WindowDimming::WindowState& WindowDimming::stateFor(QWidget& window) {
  auto state = m_windows.find(&window);

  if (state == m_windows.end()) {
    state = m_windows.insert(&window, WindowState{});
    connect(&window, &QObject::destroyed, this, [this, owner = &window] {
      m_windows.remove(owner);
    });
  }

  return state.value();
}

void WindowDimming::updateOverlay(QWidget& window, WindowState& state, int duration) {
  const bool dimmed = m_options.enabled && (state.blocked || state.requests > 0);
  const qreal target = dimmed ? m_options.opacity / 100.0 : 0.0;

  if (target > 0 && !state.overlay) {
    state.overlay = new DimmingOverlay(window);
  }

  if (state.overlay) {
    state.overlay->transition(m_options.color, target, duration);
  }
}

#include "windowdimming.moc"
