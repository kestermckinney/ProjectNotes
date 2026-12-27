// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#include "ApiRichText.h"

#include <QFont>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QUrl>

#include <algorithm>

namespace PN::Api::RichText {
namespace {

// Stands in for an image while Markdown is written, because the writer would
// escape the brackets of "[image]". A private-use character no note contains.
const QChar kImageMark(0xE000);

// The note editor's Normal Text font (RichTextEditor.qml).
void useEditorFont(QTextDocument* document)
{
    document->setUndoRedoEnabled(false);
    document->setDefaultFont(QFont(QStringLiteral("Arial"), 12));
}

struct Span { int position; int length; };

template <typename Predicate>
QList<Span> spansWhere(const QTextDocument& document, Predicate wanted)
{
    QList<Span> spans;
    for (QTextBlock block = document.begin(); block.isValid(); block = block.next())
        for (auto it = block.begin(); !it.atEnd(); ++it)
            if (it.fragment().isValid() && wanted(it.fragment().charFormat()))
                spans.append({it.fragment().position(), it.fragment().length()});
    // Last first, so replacing one leaves the positions of the others alone.
    std::reverse(spans.begin(), spans.end());
    return spans;
}

void replaceImages(QTextDocument* document, const QString& replacement)
{
    QTextCursor cursor(document);
    for (const Span& span : spansWhere(*document, [](const QTextCharFormat& f) { return f.isImageFormat(); })) {
        cursor.setPosition(span.position);
        cursor.setPosition(span.position + span.length, QTextCursor::KeepAnchor);
        cursor.insertText(replacement.repeated(span.length), QTextCharFormat());
    }
}

void parseMarkdown(QTextDocument* document, const QString& markdown)
{
    useEditorFont(document);
    document->setMarkdown(markdown, QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub)
                                        | QTextDocument::MarkdownNoHTML);
    replaceImages(document, {});
    const auto unsafeLink = [](const QTextCharFormat& format) {
        if (!format.isAnchor())
            return false;
        const QString scheme = QUrl(format.anchorHref()).scheme().toLower();
        return scheme != QLatin1String("http") && scheme != QLatin1String("https") && scheme != QLatin1String("mailto");
    };
    QTextCursor cursor(document);
    for (const Span& span : spansWhere(*document, unsafeLink)) {
        cursor.setPosition(span.position);
        cursor.setPosition(span.position + span.length, QTextCursor::KeepAnchor);
        cursor.setCharFormat(QTextCharFormat());
    }
}

} // namespace

QString toMarkdown(const QString& html)
{
    if (html.trimmed().isEmpty())
        return {};
    QTextDocument document;
    useEditorFont(&document);
    document.setHtml(html);
    replaceImages(&document, kImageMark);
    QString markdown = document.toMarkdown(QTextDocument::MarkdownDialectGitHub);
    markdown.replace(kImageMark, QStringLiteral("[image]"));
    return markdown.trimmed();
}

QString toPlainText(const QString& html)
{
    return QTextDocumentFragment::fromHtml(html).toPlainText();
}

QString fromMarkdown(const QString& markdown)
{
    if (markdown.trimmed().isEmpty())
        return {};
    QTextDocument document;
    parseMarkdown(&document, markdown);
    return document.toHtml();
}

QString appendMarkdown(const QString& html, const QString& markdown)
{
    if (toPlainText(html).trimmed().isEmpty() && !html.contains(QLatin1String("<img"), Qt::CaseInsensitive))
        return fromMarkdown(markdown);

    QTextDocument document;
    useEditorFont(&document);
    document.setHtml(html);
    QTextDocument added;
    parseMarkdown(&added, markdown);

    QTextCursor cursor(&document);
    cursor.movePosition(QTextCursor::End);
    // Plain formats, so the text does not join a list or heading the note ends with.
    cursor.insertBlock(QTextBlockFormat(), QTextCharFormat());
    cursor.insertFragment(QTextDocumentFragment(&added));
    return document.toHtml();
}

} // namespace PN::Api::RichText
