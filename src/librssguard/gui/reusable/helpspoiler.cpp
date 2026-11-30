// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/helpspoiler.h"

#include "definitions/definitions.h"
#include "gui/reusable/plaintoolbutton.h"
#include "miscellaneous/application.h"
#include "miscellaneous/iconfactory.h"
#include "network-web/webfactory.h"

#include <QAbstractTextDocumentLayout>
#include <QGridLayout>
#include <QTextBrowser>
#include <QToolButton>
#include <QVariantAnimation>
#include <QtMath>

HelpSpoiler::HelpSpoiler(QWidget* parent)
  : QWidget(parent), m_btnToggle(new QToolButton(this)), m_animation(new QVariantAnimation(this)),
    m_text(new QTextBrowser(this)), m_btnHelp(new PlainToolButton(this)) {
  setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);

  m_btnToggle->setStyleSheet(QSL("QToolButton { border: none; }"));
  m_btnToggle->setToolButtonStyle(Qt::ToolButtonStyle::ToolButtonTextBesideIcon);
  m_btnToggle->setArrowType(Qt::ArrowType::RightArrow);
  m_btnToggle->setText(tr("View more information on this"));
  m_btnToggle->setCheckable(true);
  m_btnToggle->setChecked(false);

  auto* layout = new QGridLayout(this);
  layout->setSpacing(0);
  layout->setContentsMargins(0, 0, 0, 0);
  m_btnHelp->setPadding(0);
  layout->addWidget(m_btnHelp, 0, 0);
  layout->addWidget(m_btnToggle, 0, 1, Qt::AlignmentFlag::AlignLeft);
  layout->addWidget(m_text, 1, 0, 1, 2);

  m_text->setStyleSheet(QSL("QTextBrowser { border: 1px solid palette(window-text); }"));
  m_text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  m_text->setFixedHeight(0);
  m_text->viewport()->setAutoFillBackground(false);
  m_text->setOpenLinks(false);
  m_text->setOpenExternalLinks(false);
  m_text->setVerticalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
  m_text->setHorizontalScrollBarPolicy(Qt::ScrollBarPolicy::ScrollBarAlwaysOff);
  m_text->setWordWrapMode(QTextOption::WrapMode::WrapAtWordBoundaryOrAnywhere);
  m_text->document()->setDocumentMargin(9);

  m_animation->setDuration(100);
  m_animation->setStartValue(0.0);
  m_animation->setEndValue(1.0);

  connect(m_text, &QTextBrowser::anchorClicked, this, &HelpSpoiler::onAnchorClicked);
  connect(m_animation, &QVariantAnimation::valueChanged, this, &HelpSpoiler::updateContentHeight);
  // The surrounding scroll area can change the text width while the spoiler is open.
  connect(m_text->document()->documentLayout(),
          &QAbstractTextDocumentLayout::documentSizeChanged,
          this,
          &HelpSpoiler::updateContentHeight);
  connect(m_btnToggle, &QToolButton::clicked, this, [this](bool checked) {
    m_btnToggle->setArrowType(checked ? Qt::ArrowType::DownArrow : Qt::ArrowType::RightArrow);
    m_animation->setDirection(checked ? QAbstractAnimation::Direction::Forward
                                      : QAbstractAnimation::Direction::Backward);
    m_animation->start();
  });
}

void HelpSpoiler::setHelpText(const QString& title, const QString& text, bool is_warning, bool force_html) {
  m_btnToggle->setText(title);
  setHelpText(text, is_warning, force_html);
}

void HelpSpoiler::setHelpText(const QString& text, bool is_warning, bool force_html) {
  if (force_html) {
    m_text->setHtml(text);
  }
  else {
    m_text->setText(text);
  }

  m_btnHelp->setIcon(is_warning ? qApp->icons()->fromTheme(QSL("dialog-warning"))
                                : qApp->icons()->fromTheme(QSL("dialog-question")));
}

void HelpSpoiler::updateContentHeight() {
  const int expanded_height = qCeil(m_text->document()->size().height()) + 2 * m_text->frameWidth();
  m_text->setFixedHeight(qRound(expanded_height * m_animation->currentValue().toReal()));
}

void HelpSpoiler::onAnchorClicked(const QUrl& url) {
  qApp->web()->openUrlInExternalBrowser(url.toString());
}
