#pragma once

#include <QByteArray>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace hwiqr {

struct ByteArrayLess {
    bool operator()(const QByteArray& left, const QByteArray& right) const noexcept;
};

using PsbtMap = std::map<QByteArray, QByteArray, ByteArrayLess>;

struct PsbtDocument {
    QByteArray raw;
    QByteArray unsigned_transaction;
    PsbtMap global;
    std::vector<PsbtMap> inputs;
    std::vector<PsbtMap> outputs;

    [[nodiscard]] bool containsFingerprint(const QByteArray& fingerprint) const;
    [[nodiscard]] static std::optional<PsbtDocument> parse(const QByteArray& bytes, QString& error);
};

struct SignedPsbtValidation {
    bool valid{false};
    bool signed_inputs{false};
    QString error;
};

[[nodiscard]] SignedPsbtValidation validateSignedPsbt(
    const PsbtDocument& original, const PsbtDocument& candidate, const QByteArray& fingerprint);

} // namespace hwiqr
