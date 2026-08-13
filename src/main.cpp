#include "account.h"
#include "descriptor.h"
#include "profile_store.h"
#include "psbt.h"
#include "qr_dialog.h"
#include "ur_codec.h"

#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QTextStream>

#include <cstdio>
#include <memory>
#include <optional>

namespace hwiqr {
namespace {

struct Invocation {
    QString command;
    QStringList arguments;
    QString fingerprint;
    QString chain;
    bool stdin_mode{false};
};

void writeJson(const QJsonValue& value)
{
    QFile output;
    output.open(stdout, QIODevice::WriteOnly);
    if (value.isArray()) output.write(QJsonDocument{value.toArray()}.toJson(QJsonDocument::Compact));
    else output.write(QJsonDocument{value.toObject()}.toJson(QJsonDocument::Compact));
    output.write("\n");
}

QJsonObject errorResponse(const QString& message, int code = -1)
{
    return {{QStringLiteral("error"), message}, {QStringLiteral("code"), code}};
}

std::optional<Invocation> parseInvocation(int argc, char* argv[], QString& error)
{
    QStringList tokens;
    for (int i{1}; i < argc; ++i) tokens.append(QString::fromLocal8Bit(argv[i]));
    Invocation invocation;
    for (qsizetype i{0}; i < tokens.size();) {
        if (tokens.at(i) == QLatin1String("--stdin")) {
            invocation.stdin_mode = true;
            tokens.removeAt(i);
        } else if (tokens.at(i) == QLatin1String("--fingerprint") || tokens.at(i) == QLatin1String("-f")) {
            if (i + 1 >= tokens.size()) { error = QStringLiteral("--fingerprint requires a value"); return std::nullopt; }
            invocation.fingerprint = tokens.at(i + 1).toLower();
            tokens.removeAt(i); tokens.removeAt(i);
        } else if (tokens.at(i) == QLatin1String("--chain")) {
            if (i + 1 >= tokens.size()) { error = QStringLiteral("--chain requires a value"); return std::nullopt; }
            invocation.chain = tokens.at(i + 1).toLower();
            tokens.removeAt(i); tokens.removeAt(i);
        } else {
            ++i;
        }
    }
    if (invocation.stdin_mode) {
        QFile input;
        input.open(stdin, QIODevice::ReadOnly);
        const QString request{QString::fromUtf8(input.readAll()).trimmed()};
        if (request.isEmpty()) { error = QStringLiteral("--stdin received no command"); return std::nullopt; }
        tokens.append(request.split(QRegularExpression{QStringLiteral("\\s+")}, Qt::SkipEmptyParts));
    }
    if (tokens.isEmpty()) { error = QStringLiteral("No command was provided"); return std::nullopt; }
    invocation.command = tokens.takeFirst().toLower();
    invocation.arguments = std::move(tokens);
    return invocation;
}

std::optional<QByteArray> scanCbor(const QString& type, const QString& title, const QString& instructions)
{
    ScanDialog dialog{type, title, instructions};
    if (dialog.exec() != QDialog::Accepted) return std::nullopt;
    return dialog.cbor();
}

std::optional<AccountRecord> scanAccount(QString& error, QByteArray& cbor)
{
    const auto scanned{scanCbor(QStringLiteral("crypto-account"), QStringLiteral("Enroll QR signer"),
                                QStringLiteral("On Jade or SeedSigner, export the native SegWit singlesig account QR for account 0, then show it to this camera."))};
    if (!scanned) return std::nullopt;
    cbor = *scanned;
    return AccountRecord::fromCryptoAccountCbor(cbor, error);
}

QJsonArray enumerate(ProfileStore& store, std::optional<Profile>& profile)
{
    if (!profile) {
        QString error;
        QByteArray cbor;
        const auto account{scanAccount(error, cbor)};
        if (!account) {
            if (!error.isEmpty()) return {errorResponse(error)};
            return {};
        }
        if (!store.saveEnrollment(*account, cbor, error)) return {errorResponse(error)};
        profile = Profile{account->fingerprintHex(), account->networkName(), QStringLiteral("QR air-gapped signer"), account->commitment()};
    }
    return {QJsonObject{
        {QStringLiteral("type"), QStringLiteral("qr")},
        {QStringLiteral("model"), profile->model},
        {QStringLiteral("path"), QStringLiteral("profile:") + profile->fingerprint},
        {QStringLiteral("label"), profile->model},
        {QStringLiteral("fingerprint"), profile->fingerprint},
        {QStringLiteral("needs_pin_sent"), false},
        {QStringLiteral("needs_passphrase_sent"), false},
    }};
}

QJsonObject getDescriptors(const Invocation& invocation, const Profile& profile,
                           std::optional<QByteArray> pending)
{
    if (invocation.arguments.size() != 2 || invocation.arguments.at(0) != QLatin1String("--account") ||
        invocation.arguments.at(1) != QLatin1String("0")) {
        return errorResponse(QStringLiteral("Version 1 supports only getdescriptors --account 0"));
    }
    if (invocation.fingerprint != profile.fingerprint) return errorResponse(QStringLiteral("Requested fingerprint does not match enrolled signer"));
    const auto requested_network{networkFromChain(invocation.chain)};
    if (!requested_network) return errorResponse(QStringLiteral("Unsupported Bitcoin chain"));
    const Network profile_network{profile.network == QLatin1String("main") ? Network::Main : Network::Test};
    if (*requested_network != profile_network) return errorResponse(QStringLiteral("Bitcoin Core chain does not match the enrolled account network"));

    QString error;
    QByteArray cbor;
    std::optional<AccountRecord> account;
    if (pending) {
        cbor = *pending;
        account = AccountRecord::fromCryptoAccountCbor(cbor, error);
    }
    if (!account) {
        error.clear();
        account = scanAccount(error, cbor);
    }
    if (!account) return errorResponse(error.isEmpty() ? QStringLiteral("Account scan was cancelled") : error);
    if (account->fingerprintHex() != profile.fingerprint || account->commitment() != profile.account_commitment) {
        return errorResponse(QStringLiteral("Scanned account does not match the enrolled signer"));
    }
    if (account->network != *requested_network) return errorResponse(QStringLiteral("Scanned account network does not match Bitcoin Core"));

    return {
        {QStringLiteral("receive"), QJsonArray{descriptorFor(*account, false)}},
        {QStringLiteral("internal"), QJsonArray{descriptorFor(*account, true)}},
    };
}

QJsonObject signTransaction(const Invocation& invocation, const Profile& profile)
{
    if (invocation.arguments.size() != 1) return errorResponse(QStringLiteral("signtx requires one base64 PSBT"));
    if (invocation.fingerprint != profile.fingerprint) return errorResponse(QStringLiteral("Requested fingerprint does not match enrolled signer"));
    const auto requested_network{networkFromChain(invocation.chain)};
    if (!requested_network) return errorResponse(QStringLiteral("Unsupported Bitcoin chain"));
    const Network profile_network{profile.network == QLatin1String("main") ? Network::Main : Network::Test};
    if (*requested_network != profile_network) return errorResponse(QStringLiteral("Bitcoin Core chain does not match the enrolled account network"));
    const auto decoded{QByteArray::fromBase64Encoding(invocation.arguments.first().toLatin1(), QByteArray::AbortOnBase64DecodingErrors)};
    if (!decoded) return errorResponse(QStringLiteral("signtx received invalid base64"));
    QString error;
    const auto original{PsbtDocument::parse(*decoded, error)};
    if (!original) return errorResponse(error);
    const QByteArray fingerprint{QByteArray::fromHex(profile.fingerprint.toLatin1())};
    if (!original->containsFingerprint(fingerprint)) return errorResponse(QStringLiteral("PSBT does not contain the enrolled signer fingerprint"));

    DisplayDialog display{*decoded};
    if (display.exec() != QDialog::Accepted) return errorResponse(QStringLiteral("Transaction signing was cancelled"));
    const auto signed_cbor{scanCbor(QStringLiteral("crypto-psbt"), QStringLiteral("Scan signed PSBT"),
                                    QStringLiteral("Show the signed crypto-psbt from the air-gapped signer to this camera."))};
    if (!signed_cbor) return errorResponse(QStringLiteral("Signed transaction scan was cancelled"));
    const auto signed_bytes{decodeByteStringCbor(*signed_cbor)};
    if (!signed_bytes) return errorResponse(QStringLiteral("Signed QR does not contain a valid crypto-psbt byte string"));
    const auto candidate{PsbtDocument::parse(*signed_bytes, error)};
    if (!candidate) return errorResponse(error);
    const SignedPsbtValidation validation{validateSignedPsbt(*original, *candidate, fingerprint)};
    if (!validation.valid) return errorResponse(validation.error);
    return {
        {QStringLiteral("psbt"), QString::fromLatin1(signed_bytes->toBase64())},
        {QStringLiteral("signed"), validation.signed_inputs},
    };
}

bool commandMayNeedGui(const Invocation& invocation, const std::optional<Profile>& profile, const std::optional<QByteArray>& pending)
{
    if (invocation.command == QLatin1String("signtx")) return true;
    if (invocation.command == QLatin1String("enumerate")) return !profile.has_value();
    if (invocation.command == QLatin1String("getdescriptors")) return !pending.has_value();
    return false;
}

} // namespace
} // namespace hwiqr

int main(int argc, char* argv[])
{
    using namespace hwiqr;
    QCoreApplication::setOrganizationName(QStringLiteral("hwi-qr"));
    QCoreApplication::setApplicationName(QStringLiteral("hwi-qr"));

    QString parse_error;
    const auto invocation{parseInvocation(argc, argv, parse_error)};
    if (!invocation) { writeJson(errorResponse(parse_error)); return 1; }

    ProfileStore store;
    QString profile_error;
    std::optional<Profile> profile{store.load(profile_error)};
    if (!profile_error.isEmpty()) { writeJson(errorResponse(profile_error)); return 1; }

    std::optional<QByteArray> pending;
    if (invocation->command == QLatin1String("getdescriptors") && profile) {
        QString pending_error;
        pending = store.takePending(*profile, pending_error);
        if (!pending_error.isEmpty()) QTextStream{stderr} << "hwi-qr: " << pending_error << '\n';
    }

    const bool needs_gui{commandMayNeedGui(*invocation, profile, pending)};
    std::unique_ptr<QCoreApplication> application;
    if (needs_gui) application = std::make_unique<QApplication>(argc, argv);
    else application = std::make_unique<QCoreApplication>(argc, argv);

    if (invocation->command == QLatin1String("enumerate")) {
        writeJson(enumerate(store, profile));
        return 0;
    }
    if (invocation->command == QLatin1String("profile")) {
        if (invocation->arguments == QStringList{QStringLiteral("status")}) {
            if (!profile) writeJson(QJsonObject{{QStringLiteral("enrolled"), false}});
            else writeJson(QJsonObject{{QStringLiteral("enrolled"), true}, {QStringLiteral("fingerprint"), profile->fingerprint},
                                       {QStringLiteral("network"), profile->network}, {QStringLiteral("model"), profile->model}});
            return 0;
        }
        if (invocation->arguments == QStringList{QStringLiteral("forget")}) {
            QString error;
            if (!store.forget(error)) writeJson(errorResponse(error));
            else writeJson(QJsonObject{});
            return 0;
        }
        writeJson(errorResponse(QStringLiteral("Use profile status or profile forget")));
        return 1;
    }
    if (!profile) {
        writeJson(errorResponse(QStringLiteral("No QR signer is enrolled; run enumerate from a desktop session first")));
        return 1;
    }
    if (invocation->command == QLatin1String("getdescriptors")) {
        writeJson(getDescriptors(*invocation, *profile, pending));
        return 0;
    }
    if (invocation->command == QLatin1String("signtx")) {
        writeJson(signTransaction(*invocation, *profile));
        return 0;
    }
    if (invocation->command == QLatin1String("displayaddress")) {
        writeJson(errorResponse(QStringLiteral("displayaddress is unsupported: host display cannot prove hardware verification")));
        return 0;
    }
    writeJson(errorResponse(QStringLiteral("Unsupported command: %1").arg(invocation->command)));
    return 1;
}
