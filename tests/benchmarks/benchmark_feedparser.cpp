// For license of this file, see <project-root-folder>/LICENSE.md.

#include <librssguard/definitions/definitions.h>
#include <src/parsers/feedparser.h>

#include <QTest>

namespace {
  constexpr int article_count = 50;

  // Exposes the description extraction shared by the XML parsers.
  class DescriptionParser : public FeedParser {
    public:
      explicit DescriptionParser(const QString& data)
        : FeedParser(data) {
      }

      QStringList descriptions() const {
        QStringList descriptions;

        for (QDomElement item = m_xml.documentElement().firstChildElement(); !item.isNull();
             item = item.nextSiblingElement()) {
          descriptions.append(xmlRawChild(item));
        }

        return descriptions;
      }
  };

  // Article text of a usual size, with markup and entities.
  QString articleHtml(int article) {
    QString html;

    for (int paragraph = 0; paragraph < 6; paragraph++) {
      html += QSL("<p>Paragraph %1 of article %2 with <a href=\"https://example.org/a/%2?x=1&amp;y=%1\">a link</a>, "
                  "some <em>emphasis</em>, an entity &amp; a dash &ndash; and plain text which goes on for a while "
                  "so that the paragraph has a realistic length of a few hundred characters in total.</p>\n")
        .arg(paragraph)
        .arg(article);
    }

    return html;
  }
} // namespace

class BenchmarkFeedParser : public QObject {
  Q_OBJECT

  private slots:
    void benchmarksDescriptionExtraction_data();
    void benchmarksDescriptionExtraction();
};

void BenchmarkFeedParser::benchmarksDescriptionExtraction_data() {
  QTest::addColumn<bool>("cdata");

  QTest::newRow("escaped text") << false;
  QTest::newRow("cdata") << true;
}

void BenchmarkFeedParser::benchmarksDescriptionExtraction() {
  QFETCH(bool, cdata);

  QString data = QSL("<feed>");

  for (int i = 0; i < article_count; i++) {
    const QString html = articleHtml(i);

    data += QSL("<description>%1</description>\n").arg(cdata ? QSL("<![CDATA[%1]]>").arg(html) : html.toHtmlEscaped());
  }

  data += QSL("</feed>");

  const DescriptionParser parser(data);
  QStringList descriptions;

  QBENCHMARK{
    descriptions = parser.descriptions();
  }

  QCOMPARE(descriptions.size(), article_count);
  QCOMPARE(descriptions.constFirst(), articleHtml(0));
  QCOMPARE(descriptions.constLast(), articleHtml(article_count - 1));
}

QTEST_MAIN(BenchmarkFeedParser)

#include "benchmark_feedparser.moc"
