// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <QString>

// Notes are stored as the HTML QTextDocument writes; API clients read and
// write Markdown.
namespace PN::Api::RichText {

// Images become "[image]".
QString toMarkdown(const QString& html);
QString toPlainText(const QString& html);

// Raw HTML in the Markdown stays text, images are dropped, and only web and
// mail links are kept, so a note can never make the app load something.
QString fromMarkdown(const QString& markdown);

// `html` with the Markdown added after its last paragraph. The existing content
// keeps its formatting.
QString appendMarkdown(const QString& html, const QString& markdown);

} // namespace PN::Api::RichText
