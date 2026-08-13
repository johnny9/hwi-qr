#pragma once

#include <QByteArray>
#include <QString>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace hwiqr {

enum class Network { Main, Test };

struct AccountRecord {
    std::uint32_t fingerprint{};
    std::uint32_t parent_fingerprint{};
    Network network{Network::Main};
    std::array<std::uint8_t, 33> public_key{};
    std::array<std::uint8_t, 32> chain_code{};
    std::vector<std::uint32_t> path;

    [[nodiscard]] QString fingerprintHex() const;
    [[nodiscard]] QString networkName() const;
    [[nodiscard]] QByteArray commitment() const;
    [[nodiscard]] QString accountXpub() const;

    [[nodiscard]] static std::optional<AccountRecord> fromCryptoAccountCbor(
        const QByteArray& cbor, QString& error);
};

[[nodiscard]] std::optional<Network> networkFromChain(const QString& chain);

} // namespace hwiqr
