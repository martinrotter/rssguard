// For license of this file, see <project-root-folder>/LICENSE.md.

#include <librssguard/definitions/definitions.h>
#include <src/parsers/feedparser.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QTest>

namespace {
  // Exposes the description extraction shared by the XML parsers.
  class RawChildParser : public FeedParser {
    public:
      explicit RawChildParser(const QString& data)
        : FeedParser(data) {
      }

      QString rawChild() const {
        return xmlRawChild(m_xml.documentElement().firstChildElement(QSL("d")));
      }
  };

  // Minimal parser of articles in XML and JSON documents.
  class ArticlesParser : public FeedParser {
    public:
      explicit ArticlesParser(const QString& data, DataType data_type)
        : FeedParser(data, data_type) {
      }

    protected:
      QDomNodeList xmlMessageElements() override {
        return m_xml.elementsByTagName(QSL("item"));
      }

      QString xmlMessageTitle(const QDomElement& msg_element) const override {
        return msg_element.firstChildElement(QSL("title")).text();
      }

      QJsonArray jsonMessageElements() override {
        return m_json.array();
      }

      QString jsonMessageTitle(const QJsonObject& msg_element) const override {
        return msg_element.value(QSL("title")).toString();
      }

      QString jsonMessageRawContents(const QJsonObject& msg_element) const override {
        return QJsonDocument(msg_element).toJson(QJsonDocument::JsonFormat::Compact);
      }
  };

  QString wrap(const QString& inner_xml) {
    return QSL("<r><d>%1</d></r>").arg(inner_xml);
  }

  // Escapes text for an XML text node, with line breaks kept exactly.
  QString escapeForXml(const QString& text) {
    QString escaped;

    for (const QChar ch : text) {
      switch (ch.unicode()) {
        case u'&':
          escaped += QSL("&amp;");
          break;

        case u'<':
          escaped += QSL("&lt;");
          break;

        case u'>':
          escaped += QSL("&gt;");
          break;

        case u'\r':
          escaped += QSL("&#13;");
          break;

        default:
          escaped += ch;
          break;
      }
    }

    return escaped;
  }
} // namespace

class TestFeedParser : public QObject {
  Q_OBJECT

  private slots:
    void rawChild_data();
    void rawChild();
    void rawChildKeepsAnyText();
    void rawChildSerializesElements();
    void rawChildWithoutRawXmlSaving();
    void rawContentsOfArticles_data();
    void rawContentsOfArticles();
};

void TestFeedParser::rawChild_data() {
  QTest::addColumn<QString>("inner_xml");
  QTest::addColumn<QString>("expected");

  QTest::newRow("empty") << QString() << QString();
  QTest::newRow("plain text") << QSL("Just some text.") << QSL("Just some text.");
  QTest::newRow("escaped html") << QSL("&lt;p&gt;Tom &amp;amp; Jerry &lt;a href=\"x\"&gt;link&lt;/a&gt;&lt;/p&gt;")
                                << QSL("<p>Tom &amp; Jerry <a href=\"x\">link</a></p>");
  QTest::newRow("cdata") << QSL("<![CDATA[<p>a &amp; b &lt; c</p>]]>") << QSL("<p>a &amp; b &lt; c</p>");
  QTest::newRow("text around cdata") << QSL("a &amp; b<![CDATA[<i>&amp;</i>]]> c &lt; d")
                                     << QSL("a & b<i>&amp;</i> c < d");
  QTest::newRow("inline elements") << QSL("text <b>bold &amp; more</b> tail &amp; end")
                                   << QSL("text <b>bold & more</b> tail & end");
  QTest::newRow("comment") << QSL("a<!-- note -->b") << QSL("a<!-- note -->b");
  QTest::newRow("escaped named entity") << QSL("x&amp;nbsp;y &amp;amp;lt; z") << QSL("x&nbsp;y &amp;lt; z");
  QTest::newRow("numeric entities") << QSL("&#169; &#x1F600; &amp;#169;")
                                    << QString::fromUtf8("\xC2\xA9 \xF0\x9F\x98\x80 &#169;");
  QTest::newRow("greater than") << QSL("a &gt; b ]]&gt; c > d") << QSL("a > b ]]> c > d");
  QTest::newRow("carriage return") << QSL("a&#13;b&#10;c") << QSL("a\rb\nc");
  QTest::newRow("quotes") << QSL("\"q\" 'a' &quot;e&quot; &apos;f&apos;") << QSL("\"q\" 'a' \"e\" 'f'");
  QTest::newRow("line breaks and tabs") << QSL(" a\n\tb\n ") << QSL(" a\n\tb\n ");
  QTest::newRow("non-latin text") << QString::fromUtf8("P\xC5\x99\xC3\xADli\xC5\xA1 \xD0\xB6\xF0\x9F\x98\x80\xC2\xA0x")
                                  << QString::fromUtf8("P\xC5\x99\xC3\xADli\xC5\xA1 \xD0\xB6\xF0\x9F\x98\x80\xC2\xA0x");
}

void TestFeedParser::rawChild() {
  QFETCH(QString, inner_xml);
  QFETCH(QString, expected);

  const RawChildParser parser(wrap(inner_xml));

  QCOMPARE(parser.rawChild(), expected);
}

void TestFeedParser::rawChildKeepsAnyText() {
  // Characters with a meaning in XML, HTML entities or XML serialization, plus some ordinary ones.
  const QString alphabet =
    QString::fromUtf8("&&&<<>>]];;##xX\"'\r\n\t  ampltgquo0123dAaz\xC5\x99\xD0\xB6\xC2\xA0\xE2\x80\x94");
  QRandomGenerator random(20261223);

  for (int i = 0; i < 4000; i++) {
    QString text;
    const int length = 1 + int(random.bounded(40));

    for (int j = 0; j < length; j++) {
      text += alphabet.at(int(random.bounded(quint32(alphabet.size()))));
    }

    if (i % 7 == 0) {
      // A character outside the Basic Multilingual Plane.
      text.insert(int(random.bounded(quint32(text.size() + 1))), QString::fromUtf8("\xF0\x9F\x98\x80"));
    }

    // Line breaks are normalized by any XML parser.
    text.replace(QSL("\r\n"), QSL("\r "));

    if (text.trimmed().isEmpty()) {
      continue;
    }

    const RawChildParser parser(wrap(escapeForXml(text)));

    QCOMPARE(parser.rawChild(), text);
  }
}

void TestFeedParser::rawChildSerializesElements() {
  // Line breaks added by the XML serialization differ, so they are left out of the comparison.
  const RawChildParser nested(wrap(QSL("<p>a <i>b &amp; <u>c</u></i></p><br/>tail")));

  QCOMPARE(nested.rawChild().remove(QL1C('\n')), QSL("<p>a <i>b & <u>c</u></i></p><br/>tail"));

  const RawChildParser cdata_in_element(wrap(QSL("<p><![CDATA[x < y]]></p>")));

  QCOMPARE(cdata_in_element.rawChild().remove(QL1C('\n')), QSL("<p><![CDATA[x < y]]></p>"));
}

void TestFeedParser::rawChildWithoutRawXmlSaving() {
  RawChildParser parser(wrap(QSL("a &amp;amp; <b>bold</b><![CDATA[<i>c</i>]]>")));

  parser.setDontUseRawXmlSaving(true);
  QCOMPARE(parser.rawChild(), QSL("a &amp; bold<i>c</i>"));
}

void TestFeedParser::rawContentsOfArticles_data() {
  QTest::addColumn<QString>("data");
  QTest::addColumn<bool>("xml");
  QTest::addColumn<QString>("raw_part");

  QTest::newRow("xml") << QSL("<rss><item><title>First</title><x:y xmlns:x=\"urn:x\">7</x:y></item>"
                              "<item><title>Second</title></item></rss>")
                       << true << QSL("<title>First</title>");
  QTest::newRow("json") << QSL("[{\"title\":\"First\",\"extra\":7},{\"title\":\"Second\"}]") << false
                        << QSL("\"extra\":7");
}

void TestFeedParser::rawContentsOfArticles() {
  QFETCH(QString, data);
  QFETCH(bool, xml);
  QFETCH(QString, raw_part);

  ArticlesParser parser(data, xml ? FeedParser::DataType::Xml : FeedParser::DataType::Json);

  // Raw contents are produced unless the caller says that nobody reads them.
  QVERIFY(parser.rawContentsNeeded());

  const QList<Message> with_raw = parser.messages();

  QCOMPARE(with_raw.size(), 2);
  QCOMPARE(with_raw.at(0).m_title, QSL("First"));
  QVERIFY2(with_raw.at(0).m_rawContents.contains(raw_part), qPrintable(with_raw.at(0).m_rawContents));
  QVERIFY(with_raw.at(1).m_rawContents.contains(QSL("Second")));

  parser.setRawContentsNeeded(false);

  const QList<Message> without_raw = parser.messages();

  QCOMPARE(without_raw.size(), 2);

  for (int i = 0; i < without_raw.size(); i++) {
    QVERIFY(without_raw.at(i).m_rawContents.isEmpty());
    QCOMPARE(without_raw.at(i).m_title, with_raw.at(i).m_title);
    QCOMPARE(without_raw.at(i).m_contents, with_raw.at(i).m_contents);
  }
}

QTEST_MAIN(TestFeedParser)

#include "test_feedparser.moc"
