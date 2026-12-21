// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/commandsearch.h"

#include <algorithm>
#include <tuple>
#include <utility>

#include <QRegularExpression>

namespace {
  enum class TokenMatch {
    None,
    Subsequence,
    Context,
    Alias,
    TitleSubstring,
    TitleWordPrefix,
    TitleWord
  };

  struct RankedMatch {
    int id;
    int phraseScore;
    int weakestTokenScore;
    int tokenScore;
    bool enabled;
    int contextPriority;

    auto sortKey() const {
      return std::tie(phraseScore, weakestTokenScore, tokenScore, enabled, contextPriority);
    }
  };

  QString normalized(const QString& text) {
    static const QRegularExpression separators(QStringLiteral("[^\\p{L}\\p{M}\\p{N}]+"));
    QString normalized_text = text.normalized(QString::NormalizationForm_KC).toCaseFolded();
    return normalized_text.replace(separators, QStringLiteral(" ")).trimmed();
  }

  bool isSubsequence(const QString& token, const QString& title) {
    if (token.size() < 3) {
      return false;
    }

    qsizetype next = 0;

    for (QChar character : title) {
      if (character == token.at(next)) {
        ++next;

        if (next == token.size()) {
          return true;
        }
      }
    }

    return false;
  }

  TokenMatch matchToken(const QString& token,
                        const QString& title,
                        const QStringList& title_words,
                        const QStringList& keywords,
                        const QString& context) {
    if (title_words.contains(token)) {
      return TokenMatch::TitleWord;
    }

    if (std::any_of(title_words.cbegin(), title_words.cend(), [&token](const QString& word) {
      return word.startsWith(token);
    })) {
      return TokenMatch::TitleWordPrefix;
    }

    if (title.contains(token)) {
      return TokenMatch::TitleSubstring;
    }

    if (std::any_of(keywords.cbegin(), keywords.cend(), [&token](const QString& alias) {
      return alias.contains(token);
    })) {
      return TokenMatch::Alias;
    }

    if (context.contains(token)) {
      return TokenMatch::Context;
    }

    if (isSubsequence(token, title)) {
      return TokenMatch::Subsequence;
    }

    return TokenMatch::None;
  }
} // namespace

QString CommandSearch::displayText(const QString& action_text) {
  QString title;
  title.reserve(action_text.size());

  for (qsizetype i = 0; i < action_text.size(); ++i) {
    const QChar character = action_text.at(i);

    if (character != QLatin1Char('&')) {
      title += character;
    }
    else if (i + 1 < action_text.size() && action_text.at(i + 1) == QLatin1Char('&')) {
      title += character;
      ++i;
    }
  }

  return title;
}

void CommandSearch::Index::setCandidates(const QVector<Candidate>& candidates) {
  m_candidates.clear();
  m_candidates.reserve(candidates.size());

  for (const Candidate& candidate : candidates) {
    QString title = normalized(candidate.title);
    QStringList title_words = title.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    QStringList keywords;
    keywords.reserve(candidate.keywords.size());

    for (const QString& alias : candidate.keywords) {
      keywords.append(normalized(alias));
    }

    m_candidates.append({candidate.id,
                         std::move(title),
                         std::move(title_words),
                         std::move(keywords),
                         normalized(candidate.context),
                         candidate.contextPriority,
                         candidate.enabled});
  }
}

QVector<int> CommandSearch::Index::matching(const QString& query) const {
  const QString phrase = normalized(query);
  QVector<int> results;

  if (phrase.isEmpty()) {
    if (query.trimmed().isEmpty()) {
      results.reserve(m_candidates.size());

      for (const IndexedCandidate& candidate : m_candidates) {
        results.append(candidate.id);
      }
    }

    return results;
  }

  const QStringList tokens = phrase.split(QLatin1Char(' '), Qt::SkipEmptyParts);
  QVector<RankedMatch> matches;
  matches.reserve(m_candidates.size());

  for (const IndexedCandidate& candidate : m_candidates) {
    int weakest_score = static_cast<int>(TokenMatch::TitleWord);
    int token_score = 0;

    for (const QString& token : tokens) {
      const auto score = static_cast<int>(matchToken(token,
                                                     candidate.title,
                                                     candidate.titleWords,
                                                     candidate.keywords,
                                                     candidate.context));
      weakest_score = std::min(score, weakest_score);

      if (weakest_score == 0) {
        break;
      }

      token_score += score;
    }

    if (weakest_score > 0) {
      int phrase_score = 0;

      if (candidate.title == phrase) {
        phrase_score = 2;
      }
      else if (candidate.title.startsWith(phrase)) {
        phrase_score = 1;
      }

      matches.append({candidate.id,
                      phrase_score,
                      weakest_score,
                      token_score,
                      candidate.enabled,
                      candidate.contextPriority});
    }
  }

  std::stable_sort(matches.begin(), matches.end(), [](const RankedMatch& left, const RankedMatch& right) {
    return left.sortKey() > right.sortKey();
  });
  results.reserve(matches.size());

  for (const RankedMatch& match : matches) {
    results.append(match.id);
  }

  return results;
}
