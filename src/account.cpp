#include "account.h"

#include <QCborArray>
#include <QCborMap>
#include <QCborParserError>
#include <QCborValue>
#include <QCryptographicHash>

#include <algorithm>
#include <limits>

namespace hwiqr {
namespace {

constexpr std::uint32_t HARDENED{0x80000000U};

std::optional<QCborValue> unwrapTag(const QCborValue& value, std::uint64_t expected, QString& error)
{
    if (!value.isTag() || static_cast<std::uint64_t>(value.tag()) != expected) {
        error = QStringLiteral("Expected crypto-account CBOR tag %1").arg(expected);
        return std::nullopt;
    }
    return value.taggedValue();
}

std::optional<std::uint32_t> cborUint(const QCborValue& value)
{
    if (!value.isInteger()) return std::nullopt;
    const qint64 number{value.toInteger()};
    if (number < 0 || number > std::numeric_limits<std::uint32_t>::max()) return std::nullopt;
    return static_cast<std::uint32_t>(number);
}

void appendU32(QByteArray& bytes, std::uint32_t value)
{
    bytes.append(static_cast<char>((value >> 24U) & 0xffU));
    bytes.append(static_cast<char>((value >> 16U) & 0xffU));
    bytes.append(static_cast<char>((value >> 8U) & 0xffU));
    bytes.append(static_cast<char>(value & 0xffU));
}

QByteArray doubleSha256(const QByteArray& input)
{
    return QCryptographicHash::hash(QCryptographicHash::hash(input, QCryptographicHash::Sha256),
                                    QCryptographicHash::Sha256);
}

QString base58(const QByteArray& input)
{
    static constexpr char ALPHABET[]{"123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"};
    int zeroes{0};
    while (zeroes < input.size() && input.at(zeroes) == 0) ++zeroes;

    std::vector<unsigned char> encoded(static_cast<std::size_t>((input.size() - zeroes) * 138 / 100 + 1));
    std::size_t length{0};
    for (int i{zeroes}; i < input.size(); ++i) {
        int carry{static_cast<unsigned char>(input.at(i))};
        std::size_t position{0};
        for (auto it{encoded.rbegin()}; (carry != 0 || position < length) && it != encoded.rend(); ++it, ++position) {
            carry += 256 * *it;
            *it = static_cast<unsigned char>(carry % 58);
            carry /= 58;
        }
        length = position;
    }
    auto it{encoded.begin() + static_cast<std::ptrdiff_t>(encoded.size() - length)};
    while (it != encoded.end() && *it == 0) ++it;
    QString result(zeroes, QLatin1Char('1'));
    while (it != encoded.end()) result.append(QLatin1Char(ALPHABET[*it++]));
    return result;
}

} // namespace

QString AccountRecord::fingerprintHex() const
{
    return QStringLiteral("%1").arg(fingerprint, 8, 16, QLatin1Char('0'));
}

QString AccountRecord::networkName() const
{
    return network == Network::Main ? QStringLiteral("main") : QStringLiteral("test");
}

QByteArray AccountRecord::commitment() const
{
    QByteArray normalized{"hwi-qr-account-v1", 17};
    normalized.append(network == Network::Main ? '\0' : '\1');
    appendU32(normalized, fingerprint);
    appendU32(normalized, parent_fingerprint);
    appendU32(normalized, static_cast<std::uint32_t>(path.size()));
    for (const std::uint32_t child : path) appendU32(normalized, child);
    normalized.append(reinterpret_cast<const char*>(public_key.data()), static_cast<qsizetype>(public_key.size()));
    normalized.append(reinterpret_cast<const char*>(chain_code.data()), static_cast<qsizetype>(chain_code.size()));
    appendU32(normalized, 404); // wpkh script expression
    return QCryptographicHash::hash(normalized, QCryptographicHash::Sha256);
}

QString AccountRecord::accountXpub() const
{
    QByteArray serialized;
    serialized.reserve(82);
    appendU32(serialized, network == Network::Main ? 0x0488b21eU : 0x043587cfU);
    serialized.append(static_cast<char>(path.size()));
    appendU32(serialized, parent_fingerprint);
    appendU32(serialized, path.back());
    serialized.append(reinterpret_cast<const char*>(chain_code.data()), static_cast<qsizetype>(chain_code.size()));
    serialized.append(reinterpret_cast<const char*>(public_key.data()), static_cast<qsizetype>(public_key.size()));
    serialized.append(doubleSha256(serialized).left(4));
    return base58(serialized);
}

std::optional<AccountRecord> AccountRecord::fromCryptoAccountCbor(const QByteArray& cbor, QString& error)
{
    QCborParserError parser_error;
    const QCborValue root{QCborValue::fromCbor(cbor, &parser_error)};
    if (parser_error.error != QCborError::NoError || !root.isMap()) {
        error = QStringLiteral("Invalid crypto-account CBOR");
        return std::nullopt;
    }
    const QCborMap root_map{root.toMap()};
    const auto fingerprint{cborUint(root_map.value(1))};
    const QCborValue outputs_value{root_map.value(2)};
    if (!fingerprint || !outputs_value.isArray() || outputs_value.toArray().isEmpty()) {
        error = QStringLiteral("crypto-account must contain a fingerprint and at least one output");
        return std::nullopt;
    }

    std::optional<QCborValue> hdkey_value;
    for (const QCborValue& output : outputs_value.toArray()) {
        if (!output.isTag() || static_cast<std::uint64_t>(output.tag()) != 404U) continue;
        if (hdkey_value) {
            error = QStringLiteral("crypto-account contains more than one native SegWit output");
            return std::nullopt;
        }
        const auto hdkey{unwrapTag(output.taggedValue(), 303, error)};
        if (!hdkey || !hdkey->isMap()) {
            if (error.isEmpty()) error = QStringLiteral("crypto-account native SegWit output does not contain an HD key");
            return std::nullopt;
        }
        hdkey_value = *hdkey;
    }
    if (!hdkey_value) {
        error = QStringLiteral("crypto-account does not contain a native SegWit output");
        return std::nullopt;
    }

    const QCborMap hdkey{hdkey_value->toMap()};
    const QByteArray public_key{hdkey.value(3).toByteArray()};
    const QByteArray chain_code{hdkey.value(4).toByteArray()};
    if (public_key.size() != 33 || chain_code.size() != 32 ||
        (static_cast<unsigned char>(public_key.at(0)) != 2U && static_cast<unsigned char>(public_key.at(0)) != 3U)) {
        error = QStringLiteral("crypto-account contains an invalid compressed public key or chain code");
        return std::nullopt;
    }

    Network network{Network::Main};
    if (hdkey.contains(5)) {
        const auto use_info{unwrapTag(hdkey.value(5), 305, error)};
        if (!use_info || !use_info->isMap()) return std::nullopt;
        const QCborMap use_map{use_info->toMap()};
        const auto coin_type{cborUint(use_map.value(1))};
        const auto network_id{cborUint(use_map.value(2))};
        if (!coin_type || *coin_type != 0 || !network_id || *network_id > 1) {
            error = QStringLiteral("Only Bitcoin mainnet and test-network crypto-account records are supported");
            return std::nullopt;
        }
        network = *network_id == 0 ? Network::Main : Network::Test;
    }

    const auto origin_value{unwrapTag(hdkey.value(6), 304, error)};
    if (!origin_value || !origin_value->isMap()) return std::nullopt;
    const QCborMap origin{origin_value->toMap()};
    const auto origin_fingerprint{cborUint(origin.value(2))};
    const auto depth{cborUint(origin.value(3))};
    const QCborValue components_value{origin.value(1)};
    if (!origin_fingerprint || *origin_fingerprint != *fingerprint || !depth ||
        !components_value.isArray() || components_value.toArray().size() != 6) {
        error = QStringLiteral("crypto-account origin is incomplete or has a conflicting fingerprint");
        return std::nullopt;
    }
    const QCborArray components = components_value.toArray();
    std::vector<std::uint32_t> path;
    for (qsizetype i{0}; i < components.size(); i += 2) {
        const auto child{cborUint(components.at(i))};
        if (!child || !components.at(i + 1).isBool()) {
            error = QStringLiteral("crypto-account origin path component %1 is invalid").arg(i / 2);
            return std::nullopt;
        }
        path.push_back(*child | (components.at(i + 1).toBool() ? HARDENED : 0U));
    }
    const std::uint32_t expected_coin{network == Network::Main ? 0U : 1U};
    if (*depth != 3 || path != std::vector<std::uint32_t>{84U | HARDENED, expected_coin | HARDENED, HARDENED}) {
        error = QStringLiteral("Version 1 requires native SegWit account 0 at m/84'/%1'/0'").arg(expected_coin);
        return std::nullopt;
    }
    const auto parent_fingerprint{cborUint(hdkey.value(8))};
    if (!parent_fingerprint) {
        error = QStringLiteral("crypto-account is missing the account parent fingerprint");
        return std::nullopt;
    }

    AccountRecord result;
    result.fingerprint = *fingerprint;
    result.parent_fingerprint = *parent_fingerprint;
    result.network = network;
    result.path = std::move(path);
    std::copy(public_key.begin(), public_key.end(), reinterpret_cast<char*>(result.public_key.data()));
    std::copy(chain_code.begin(), chain_code.end(), reinterpret_cast<char*>(result.chain_code.data()));
    return result;
}

std::optional<Network> networkFromChain(const QString& chain)
{
    if (chain == QLatin1String("main")) return Network::Main;
    if (chain == QLatin1String("test") || chain == QLatin1String("testnet") ||
        chain == QLatin1String("testnet4") || chain == QLatin1String("signet") || chain == QLatin1String("regtest")) {
        return Network::Test;
    }
    return std::nullopt;
}

} // namespace hwiqr
