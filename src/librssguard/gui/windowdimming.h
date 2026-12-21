// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef WINDOWDIMMING_H
#define WINDOWDIMMING_H

#include <QColor>
#include <QHash>
#include <QObject>
#include <QPointer>

class QApplication;
class QWidget;
class DimmingOverlay;

class WindowDimming final : public QObject {
  public:
    struct Options {
      bool enabled = false;
      QColor color = Qt::black;
      int opacity = 30;
      int fadeDuration = 0;
    };

    class Request final {
      public:
        enum class Opening {
          Animated,
          Immediate
        };

        Request(WindowDimming* dimming, QWidget* parent, Opening opening = Opening::Animated);
        ~Request();

        Q_DISABLE_COPY_MOVE(Request)

      private:
        QPointer<WindowDimming> m_dimming;
        QPointer<QWidget> m_window;
    };

    WindowDimming(QApplication& application, Options options);
    ~WindowDimming() override;

    void setOptions(Options options);

  protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

  private:
    struct WindowState {
      QPointer<DimmingOverlay> overlay;
      bool blocked = false;
      int requests = 0;
    };

    WindowState& stateFor(QWidget& window);
    void updateOverlay(QWidget& window, WindowState& state, int duration);

    QHash<QWidget*, WindowState> m_windows;
    Options m_options;
};

#endif // WINDOWDIMMING_H
