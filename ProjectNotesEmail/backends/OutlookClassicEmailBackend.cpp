// Copyright (C) 2026 Paul McKinney
// SPDX-License-Identifier: GPL-3.0-only
#include "OutlookClassicEmailBackend.h"
#include <QCoreApplication>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>
#include <QDir>
#include <QFileInfo>
#include <thread>
#include <vector>
#include <windows.h>
#include <oleauto.h>
#include <wrl/client.h>
namespace PN::Comm {
namespace {
using Microsoft::WRL::ComPtr;
VARIANT text(const QString &value)
{
    VARIANT variant;
    VariantInit(&variant);
    variant.vt = VT_BSTR;
    variant.bstrVal = SysAllocStringLen(reinterpret_cast<const OLECHAR *>(value.utf16()), UINT(value.size()));
    return variant;
}

VARIANT integer(long value)
{
    VARIANT variant;
    VariantInit(&variant);
    variant.vt = VT_I4;
    variant.lVal = value;
    return variant;
}

HRESULT call(IDispatch *target, const wchar_t *name, WORD flags, std::vector<VARIANT> args, VARIANT *result)
{
    HRESULT hr = E_POINTER;
    if (target) {
        DISPID id = DISPID_UNKNOWN;
        LPOLESTR member = const_cast<LPOLESTR>(name);
        hr = target->GetIDsOfNames(IID_NULL, &member, 1, LOCALE_USER_DEFAULT, &id);
        if (SUCCEEDED(hr)) {
            // IDispatch takes positional arguments last to first.
            std::vector<VARIANT> reversed(args.rbegin(), args.rend());
            DISPID namedPut = DISPID_PROPERTYPUT;
            DISPPARAMS params{reversed.data(), nullptr, UINT(reversed.size()), 0};
            if (flags & DISPATCH_PROPERTYPUT) {
                params.rgdispidNamedArgs = &namedPut;
                params.cNamedArgs = 1;
            }
            hr = target->Invoke(id, IID_NULL, LOCALE_USER_DEFAULT, flags, &params, result, nullptr, nullptr);
        }
    }
    for (VARIANT &arg : args)
        VariantClear(&arg);
    return hr;
}

// A method or property that returns an object; null on any failure.
ComPtr<IDispatch> get(IDispatch *target, const wchar_t *name, std::vector<VARIANT> args = {})
{
    VARIANT result;
    VariantInit(&result);
    ComPtr<IDispatch> dispatch;
    if (SUCCEEDED(call(target, name, DISPATCH_METHOD | DISPATCH_PROPERTYGET, std::move(args), &result))
        && result.vt == VT_DISPATCH)
        dispatch = result.pdispVal;
    VariantClear(&result);
    return dispatch;
}

bool put(IDispatch *target, const wchar_t *name, VARIANT value)
{
    return SUCCEEDED(call(target, name, DISPATCH_PROPERTYPUT, {value}, nullptr));
}

bool invoke(IDispatch *target, const wchar_t *name, std::vector<VARIANT> args = {})
{
    VARIANT result;
    VariantInit(&result);
    const HRESULT hr = call(target, name, DISPATCH_METHOD, std::move(args), &result);
    VariantClear(&result);
    return SUCCEEDED(hr);
}

// A string property; false on any failure.
bool getText(IDispatch *target, const wchar_t *name, QString *value)
{
    VARIANT result;
    VariantInit(&result);
    const bool ok = SUCCEEDED(call(target, name, DISPATCH_PROPERTYGET, {}, &result)) && result.vt == VT_BSTR;
    if (ok) *value = QString::fromWCharArray(result.bstrVal, int(SysStringLen(result.bstrVal)));
    VariantClear(&result);
    return ok;
}

const auto kDotAll = QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption;

// The style blocks ahead of a document's <body>, concatenated.
QString headStyles(const QString &html, qsizetype bodyStart)
{
    static const QRegularExpression stylePattern(QStringLiteral("<style[^>]*>.*?</style>"), kDotAll);
    QString styles;
    for (auto it = stylePattern.globalMatch(html.left(bodyStart)); it.hasNext();)
        styles += it.next().captured(0);
    return styles;
}

// Lower-cased class names that the selectors in some style blocks name.
QSet<QString> selectorClasses(QString styles)
{
    static const QRegularExpression declarations(QStringLiteral("\\{[^{}]*\\}"));
    static const QRegularExpression comments(QStringLiteral("/\\*.*?\\*/"), kDotAll);
    static const QRegularExpression className(QStringLiteral("\\.([A-Za-z_][\\w-]*)"));
    styles.remove(comments);
    // Drop declaration blocks, innermost first, so only selector text remains.
    for (qsizetype before = -1; before != styles.size();) {
        before = styles.size();
        styles.replace(declarations, QStringLiteral(" "));
    }
    QSet<QString> names;
    for (auto it = className.globalMatch(styles); it.hasNext();)
        names.insert(it.next().captured(1).toLower());
    return names;
}

// Renames the report's classes that the message's own styles also define, in
// both the report's style blocks and its content. Without this, a Word-saved
// report's p.MsoNormal rule (8pt after, 107% line height) wins over Outlook's
// and spreads out the signature's lines.
void renameSharedClasses(const QSet<QString> &shared, QString *styles, QString *content)
{
    if (shared.isEmpty()) return;
    static const QRegularExpression selector(QStringLiteral("\\.([A-Za-z_][\\w-]*)"));
    static const QRegularExpression attribute(QStringLiteral("(\\bclass\\s*=\\s*)(\"[^\"]*\"|'[^']*'|[^\\s>]+)"),
                                              QRegularExpression::CaseInsensitiveOption);
    const auto renamed = [&shared](const QString &name) {
        return shared.contains(name.toLower()) ? QStringLiteral("pn") + name : name;
    };

    QString out;
    qsizetype last = 0;
    for (auto it = selector.globalMatch(*styles); it.hasNext();) {
        const auto match = it.next();
        out += QStringView(*styles).mid(last, match.capturedStart(1) - last);
        out += renamed(match.captured(1));
        last = match.capturedEnd(1);
    }
    *styles = out + QStringView(*styles).mid(last);

    out.clear();
    last = 0;
    for (auto it = attribute.globalMatch(*content); it.hasNext();) {
        const auto match = it.next();
        QString value = match.captured(2);
        const bool quoted = value.startsWith(u'"') || value.startsWith(u'\'');
        const QString quote = quoted ? value.left(1) : QString();
        if (quoted) value = value.mid(1, value.size() - 2);
        QStringList names = value.split(u' ', Qt::SkipEmptyParts);
        for (QString &name : names) name = renamed(name);
        out += QStringView(*content).mid(last, match.capturedStart(2) - last);
        out += quote + names.join(u' ') + quote;
        last = match.capturedEnd(2);
    }
    *content = out + QStringView(*content).mid(last);
}

// Puts the requested HTML above the signature Outlook already placed in the
// message. Style blocks from a full document (a Word-saved report) join the
// message's head; its body content goes first in the message body.
QString mergeIntoBody(const QString &existing, const QString &insert)
{
    static const QRegularExpression bodyPattern(QStringLiteral("<body[^>]*>(.*)</body>"), kDotAll);
    static const QRegularExpression openBody(QStringLiteral("<body[^>]*>"), QRegularExpression::CaseInsensitiveOption);

    QString merged = existing;
    const QRegularExpressionMatch target = openBody.match(merged);
    if (!target.hasMatch()) return insert + existing;

    QString content = insert;
    QString styles;
    const QRegularExpressionMatch body = bodyPattern.match(insert);
    if (body.hasMatch()) {
        content = body.captured(1);
        styles = headStyles(insert, body.capturedStart());
        renameSharedClasses(selectorClasses(styles) & selectorClasses(headStyles(existing, target.capturedStart())),
                            &styles, &content);
    }

    merged.insert(target.capturedEnd(), content);
    if (!styles.isEmpty()) {
        const qsizetype head = merged.indexOf(QStringLiteral("</head>"), 0, Qt::CaseInsensitive);
        if (head >= 0 && head < target.capturedStart()) merged.insert(head, styles);
    }
    return merged;
}


EmailHandoffResult present(const EmailRequest &request)
{
    EmailHandoffResult result;
    result.operationId = request.operationId;
    ComPtr<IDispatch> mail;
    auto fail = [&]() {
        // Discard our incomplete composer so retry cannot leave duplicate drafts.
        if (mail) invoke(mail.Get(), L"Close", {integer(1)});
        result.error = {QStringLiteral("outlook-classic-compose-failed"), {},
                        RetryKind::ReviewAndRetry, OutcomeCertainty::Certain};
        return result;
    };
    for (const Artifact &attachment : request.attachments) {
        const QFileInfo file(attachment.absolutePath);
        if (!file.isFile() || !file.isReadable()) return fail();
    }
    CLSID classId;
    if (FAILED(CLSIDFromProgID(L"Outlook.Application", &classId))) return fail();
    ComPtr<IDispatch> outlook;
    ComPtr<IUnknown> running;
    if (SUCCEEDED(GetActiveObject(classId, nullptr, &running))) running.As(&outlook);
    if (!outlook && FAILED(CoCreateInstance(classId, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&outlook))))
        return fail();
    mail = get(outlook.Get(), L"CreateItem", {integer(0)});
    if (!mail || !put(mail.Get(), L"Subject", text(request.subject))) return fail();
    // Select HTML before signature initialization; changing format afterwards
    // can strip the signature formatting and its embedded images.
    if (!request.html.isEmpty() && !put(mail.Get(), L"BodyFormat", integer(2))) return fail();
    const auto recipients = get(mail.Get(), L"Recipients");
    for (const EmailAddress &address : request.recipients) {
        const auto recipient = get(recipients.Get(), L"Add", {text(address.address)});
        const long role = address.role == RecipientRole::To ? 1 : address.role == RecipientRole::Cc ? 2 : 3;
        if (!recipient || !put(recipient.Get(), L"Type", integer(role))) return fail();
    }
    const auto attachments = get(mail.Get(), L"Attachments");
    for (const Artifact &attachment : request.attachments) {
        if (!get(attachments.Get(), L"Add", {text(QDir::toNativeSeparators(attachment.absolutePath))})) return fail();
    }
    // Display BEFORE editing the body so Outlook creates its normal signature,
    // including account-specific formatting and embedded signature images.
    AllowSetForegroundWindow(ASFW_ANY);
    if (!invoke(mail.Get(), L"Display")) return fail();
    const auto inspector = get(mail.Get(), L"GetInspector");
    if (!request.html.isEmpty()) {
        // Merge into the HTMLBody Outlook built on Display, which already holds
        // the signature and its image references; overwriting it with only our
        // content would drop the signature. Don't use the Word editor's
        // InsertFile here: Outlook treats it as Attach File and the body
        // arrives as an .html attachment.
        QString existing;
        if (!getText(mail.Get(), L"HTMLBody", &existing)) return fail();
        if (!put(mail.Get(), L"HTMLBody", text(mergeIntoBody(existing, request.html)))) return fail();
    }
    invoke(inspector.Get(), L"Activate");
    result.certainty = OutcomeCertainty::Certain;
    return result;
}
}
void OutlookClassicEmailBackend::cancel(const QUuid &operationId) { m_cancelled.insert(operationId); }
void OutlookClassicEmailBackend::handoff(EmailRequest request, Completion completion)
{
    if (m_cancelled.remove(request.operationId)) {
        EmailHandoffResult result;
        result.operationId = request.operationId;
        result.error = {QStringLiteral("operation-cancelled"), {}, RetryKind::None, OutcomeCertainty::Certain};
        completion(result);
        return;
    }
    const QPointer<QCoreApplication> application = QCoreApplication::instance();
    std::thread([request = std::move(request), completion = std::move(completion), application]() mutable {
        const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        EmailHandoffResult result;
        if (SUCCEEDED(initialized)) {
            result = present(request);
            CoUninitialize();
        } else {
            result.operationId = request.operationId;
            result.error = {QStringLiteral("outlook-classic-unavailable"), {}, RetryKind::ReviewAndRetry, OutcomeCertainty::Certain};
        }
        if (application)
            QMetaObject::invokeMethod(application, [completion = std::move(completion), result] { completion(result); }, Qt::QueuedConnection);
    }).detach();
}
}
