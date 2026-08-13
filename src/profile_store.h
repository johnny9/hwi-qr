#pragma once

#include "account.h"

#include <QByteArray>
#include <QString>

#include <optional>

namespace hwiqr {

struct Profile {
    QString fingerprint;
    QString network;
    QString model;
    QByteArray account_commitment;
};

class ProfileStore {
public:
    explicit ProfileStore(QString config_root = {}, QString runtime_root = {});

    [[nodiscard]] std::optional<Profile> load(QString& error) const;
    bool saveEnrollment(const AccountRecord& account, const QByteArray& account_cbor, QString& error) const;
    [[nodiscard]] std::optional<QByteArray> takePending(const Profile& profile, QString& error) const;
    bool savePending(const Profile& profile, const QByteArray& account_cbor, QString& error) const;
    bool forget(QString& error) const;

    [[nodiscard]] QString profilePath() const;
    [[nodiscard]] QString pendingPath(const QString& fingerprint) const;

private:
    QString m_config_root;
    QString m_runtime_root;
};

} // namespace hwiqr
