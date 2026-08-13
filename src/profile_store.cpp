#include "profile_store.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QRegularExpression>
#include <QStandardPaths>

namespace hwiqr {
namespace {

constexpr qint64 PENDING_LIFETIME_SECONDS{10 * 60};

bool ensurePrivateDirectory(const QString& path, QString& error)
{
    QDir directory;
    if (!directory.mkpath(path)) {
        error = QStringLiteral("Unable to create private hwi-qr directory %1").arg(path);
        return false;
    }
    if (!QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) {
        error = QStringLiteral("Unable to set private permissions on %1").arg(path);
        return false;
    }
    return true;
}

bool writePrivateJson(const QString& path, const QJsonObject& object, QString& error)
{
    QSaveFile output{path};
    if (!output.open(QIODevice::WriteOnly)) {
        error = QStringLiteral("Unable to open %1 for writing: %2").arg(path, output.errorString());
        return false;
    }
    if (!output.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)) {
        error = QStringLiteral("Unable to set private permissions on %1").arg(path);
        return false;
    }
    if (output.write(QJsonDocument{object}.toJson(QJsonDocument::Compact)) < 0 || !output.commit()) {
        error = QStringLiteral("Unable to atomically save %1: %2").arg(path, output.errorString());
        return false;
    }
    return true;
}

} // namespace

ProfileStore::ProfileStore(QString config_root, QString runtime_root)
    : m_config_root{config_root.isEmpty()
                        ? (qEnvironmentVariableIsSet("HWI_QR_CONFIG_DIR")
                               ? qEnvironmentVariable("HWI_QR_CONFIG_DIR")
                               : QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/hwi-qr"))
                        : std::move(config_root)},
      m_runtime_root{runtime_root.isEmpty()
                         ? (qEnvironmentVariableIsSet("HWI_QR_RUNTIME_DIR")
                                ? qEnvironmentVariable("HWI_QR_RUNTIME_DIR")
                                : QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation))
                         : std::move(runtime_root)}
{
    if (!m_runtime_root.isEmpty()) m_runtime_root += QStringLiteral("/hwi-qr");
}

QString ProfileStore::profilePath() const
{
    return m_config_root + QStringLiteral("/profile.json");
}

QString ProfileStore::pendingPath(const QString& fingerprint) const
{
    return m_runtime_root + QStringLiteral("/pending-") + fingerprint + QStringLiteral(".json");
}

std::optional<Profile> ProfileStore::load(QString& error) const
{
    QFile input{profilePath()};
    if (!input.exists()) return std::nullopt;
    if (!input.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Unable to read signer profile: %1").arg(input.errorString());
        return std::nullopt;
    }
    QJsonParseError parse_error;
    const QJsonDocument document{QJsonDocument::fromJson(input.readAll(), &parse_error)};
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        error = QStringLiteral("Signer profile is not valid JSON");
        return std::nullopt;
    }
    const QJsonObject object{document.object()};
    Profile profile{
        object.value(QStringLiteral("fingerprint")).toString(),
        object.value(QStringLiteral("network")).toString(),
        object.value(QStringLiteral("model")).toString(),
        QByteArray::fromHex(object.value(QStringLiteral("account_commitment")).toString().toLatin1()),
    };
    static const QRegularExpression fingerprint_pattern{QStringLiteral("^[0-9a-f]{8}$")};
    if (!fingerprint_pattern.match(profile.fingerprint).hasMatch() || profile.account_commitment.size() != 32 ||
        (profile.network != QLatin1String("main") && profile.network != QLatin1String("test"))) {
        error = QStringLiteral("Signer profile is incomplete or corrupt");
        return std::nullopt;
    }
    return profile;
}

bool ProfileStore::saveEnrollment(const AccountRecord& account, const QByteArray& account_cbor, QString& error) const
{
    if (!ensurePrivateDirectory(m_config_root, error)) return false;
    const Profile profile{account.fingerprintHex(), account.networkName(), QStringLiteral("QR air-gapped signer"), account.commitment()};
    const QJsonObject object{
        {QStringLiteral("version"), 1},
        {QStringLiteral("fingerprint"), profile.fingerprint},
        {QStringLiteral("network"), profile.network},
        {QStringLiteral("model"), profile.model},
        {QStringLiteral("account_commitment"), QString::fromLatin1(profile.account_commitment.toHex())},
    };
    if (!writePrivateJson(profilePath(), object, error)) return false;
    if (!savePending(profile, account_cbor, error)) {
        QFile::remove(profilePath());
        return false;
    }
    return true;
}

bool ProfileStore::savePending(const Profile& profile, const QByteArray& account_cbor, QString& error) const
{
    if (m_runtime_root.isEmpty()) {
        error = QStringLiteral("No private per-user runtime directory is available");
        return false;
    }
    if (!ensurePrivateDirectory(m_runtime_root, error)) return false;
    const QJsonObject object{
        {QStringLiteral("created_at"), QDateTime::currentSecsSinceEpoch()},
        {QStringLiteral("account_cbor"), QString::fromLatin1(account_cbor.toBase64())},
        {QStringLiteral("account_commitment"), QString::fromLatin1(profile.account_commitment.toHex())},
    };
    return writePrivateJson(pendingPath(profile.fingerprint), object, error);
}

std::optional<QByteArray> ProfileStore::takePending(const Profile& profile, QString& error) const
{
    const QString path{pendingPath(profile.fingerprint)};
    QFile input{path};
    if (!input.exists()) return std::nullopt;
    if (!input.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("Unable to read pending account handoff: %1").arg(input.errorString());
        return std::nullopt;
    }
    QJsonParseError parse_error;
    const QJsonDocument document{QJsonDocument::fromJson(input.readAll(), &parse_error)};
    input.close();
    QFile::remove(path);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        error = QStringLiteral("Pending account handoff is corrupt");
        return std::nullopt;
    }
    const QJsonObject object{document.object()};
    const qint64 created{object.value(QStringLiteral("created_at")).toInteger()};
    if (created <= 0 || QDateTime::currentSecsSinceEpoch() - created > PENDING_LIFETIME_SECONDS) {
        error = QStringLiteral("Pending account handoff expired; scan the account QR again");
        return std::nullopt;
    }
    const QByteArray commitment{QByteArray::fromHex(object.value(QStringLiteral("account_commitment")).toString().toLatin1())};
    if (commitment != profile.account_commitment) {
        error = QStringLiteral("Pending account handoff does not match the enrolled signer");
        return std::nullopt;
    }
    const auto decoded{QByteArray::fromBase64Encoding(object.value(QStringLiteral("account_cbor")).toString().toLatin1(),
                                                      QByteArray::AbortOnBase64DecodingErrors)};
    if (!decoded) {
        error = QStringLiteral("Pending account handoff contains invalid data");
        return std::nullopt;
    }
    return *decoded;
}

bool ProfileStore::forget(QString& error) const
{
    QString load_error;
    const auto profile{load(load_error)};
    if (!load_error.isEmpty()) {
        error = load_error;
        return false;
    }
    if (profile) QFile::remove(pendingPath(profile->fingerprint));
    if (QFile::exists(profilePath()) && !QFile::remove(profilePath())) {
        error = QStringLiteral("Unable to remove signer profile");
        return false;
    }
    return true;
}

} // namespace hwiqr
