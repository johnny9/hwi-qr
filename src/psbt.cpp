#include "psbt.h"

#include "ur_codec.h"

#include <algorithm>
#include <limits>
#include <set>

namespace hwiqr {
namespace {

class Reader {
public:
    explicit Reader(const QByteArray& bytes) : m_bytes{bytes} {}

    [[nodiscard]] qsizetype position() const { return m_position; }
    [[nodiscard]] bool atEnd() const { return m_position == m_bytes.size(); }

    std::optional<std::uint64_t> compactSize(QString& error)
    {
        const auto first{byte(error)};
        if (!first) return std::nullopt;
        if (*first < 253U) return *first;
        const int width{*first == 253U ? 2 : *first == 254U ? 4 : 8};
        const auto bytes{take(width, error)};
        if (!bytes) return std::nullopt;
        std::uint64_t value{0};
        for (int i{0}; i < width; ++i) {
            value |= static_cast<std::uint64_t>(static_cast<unsigned char>(bytes->at(i))) << (8U * static_cast<unsigned int>(i));
        }
        if ((width == 2 && value < 253U) || (width == 4 && value <= 0xffffU) || (width == 8 && value <= 0xffffffffU)) {
            error = QStringLiteral("Non-canonical CompactSize value");
            return std::nullopt;
        }
        return value;
    }

    std::optional<QByteArray> take(qsizetype length, QString& error)
    {
        if (length < 0 || m_position > m_bytes.size() - length) {
            error = QStringLiteral("Truncated PSBT");
            return std::nullopt;
        }
        const QByteArray result{m_bytes.mid(m_position, length)};
        m_position += length;
        return result;
    }

private:
    std::optional<unsigned char> byte(QString& error)
    {
        const auto data{take(1, error)};
        if (!data) return std::nullopt;
        return static_cast<unsigned char>(data->at(0));
    }

    const QByteArray& m_bytes;
    qsizetype m_position{0};
};

std::optional<PsbtMap> readMap(Reader& reader, QString& error)
{
    PsbtMap result;
    while (true) {
        const auto key_size{reader.compactSize(error)};
        if (!key_size) return std::nullopt;
        if (*key_size == 0) break;
        if (*key_size > MAX_QR_PAYLOAD_BYTES) {
            error = QStringLiteral("PSBT map key is too large");
            return std::nullopt;
        }
        const auto key{reader.take(static_cast<qsizetype>(*key_size), error)};
        const auto value_size{reader.compactSize(error)};
        if (!key || !value_size) return std::nullopt;
        if (*value_size > MAX_QR_PAYLOAD_BYTES) {
            error = QStringLiteral("PSBT map value is too large");
            return std::nullopt;
        }
        const auto value{reader.take(static_cast<qsizetype>(*value_size), error)};
        if (!value) return std::nullopt;
        if (!result.emplace(*key, *value).second) {
            error = QStringLiteral("PSBT map contains a duplicate key");
            return std::nullopt;
        }
    }
    return result;
}

std::optional<std::pair<std::size_t, std::size_t>> transactionCounts(const QByteArray& transaction, QString& error)
{
    Reader reader{transaction};
    if (!reader.take(4, error)) return std::nullopt;
    const auto input_count{reader.compactSize(error)};
    if (!input_count || *input_count == 0 || *input_count > 100000U) {
        if (error.isEmpty()) error = QStringLiteral("PSBTv0 unsigned transaction has no inputs or too many inputs");
        return std::nullopt;
    }
    for (std::uint64_t i{0}; i < *input_count; ++i) {
        if (!reader.take(36, error)) return std::nullopt;
        const auto script_size{reader.compactSize(error)};
        if (!script_size || *script_size > MAX_QR_PAYLOAD_BYTES || !reader.take(static_cast<qsizetype>(*script_size), error) ||
            !reader.take(4, error)) return std::nullopt;
    }
    const auto output_count{reader.compactSize(error)};
    if (!output_count || *output_count > 100000U) {
        if (error.isEmpty()) error = QStringLiteral("PSBTv0 unsigned transaction has too many outputs");
        return std::nullopt;
    }
    for (std::uint64_t i{0}; i < *output_count; ++i) {
        if (!reader.take(8, error)) return std::nullopt;
        const auto script_size{reader.compactSize(error)};
        if (!script_size || *script_size > MAX_QR_PAYLOAD_BYTES || !reader.take(static_cast<qsizetype>(*script_size), error)) {
            return std::nullopt;
        }
    }
    if (!reader.take(4, error) || !reader.atEnd()) {
        if (error.isEmpty()) error = QStringLiteral("PSBTv0 unsigned transaction has trailing data");
        return std::nullopt;
    }
    return std::pair{static_cast<std::size_t>(*input_count), static_cast<std::size_t>(*output_count)};
}

bool mapPreserved(const PsbtMap& original, const PsbtMap& candidate)
{
    return std::ranges::all_of(original, [&candidate](const auto& entry) {
        const auto found{candidate.find(entry.first)};
        return found != candidate.end() && found->second == entry.second;
    });
}

bool isSigningKey(const QByteArray& key)
{
    if (key.isEmpty()) return false;
    const unsigned char type{static_cast<unsigned char>(key.at(0))};
    return type == 0x02U || type == 0x07U || type == 0x08U || type == 0x13U || type == 0x14U;
}

bool hasAddedSignature(const PsbtMap& original, const PsbtMap& candidate)
{
    return std::ranges::any_of(candidate, [&original](const auto& entry) {
        return isSigningKey(entry.first) && original.find(entry.first) == original.end();
    });
}

bool onlyAddsSignatures(const PsbtMap& original, const PsbtMap& candidate)
{
    return std::ranges::all_of(candidate, [&original](const auto& entry) {
        return original.contains(entry.first) || isSigningKey(entry.first);
    });
}

} // namespace

bool ByteArrayLess::operator()(const QByteArray& left, const QByteArray& right) const noexcept
{
    return std::lexicographical_compare(left.begin(), left.end(), right.begin(), right.end(),
                                        [](char a, char b) { return static_cast<unsigned char>(a) < static_cast<unsigned char>(b); });
}

std::optional<PsbtDocument> PsbtDocument::parse(const QByteArray& bytes, QString& error)
{
    if (bytes.isEmpty() || bytes.size() > static_cast<qsizetype>(MAX_QR_PAYLOAD_BYTES)) {
        error = QStringLiteral("PSBT is empty or exceeds the 10 MiB limit");
        return std::nullopt;
    }
    Reader reader{bytes};
    const auto magic{reader.take(5, error)};
    if (!magic || *magic != QByteArray::fromHex("70736274ff")) {
        error = QStringLiteral("Invalid PSBT magic");
        return std::nullopt;
    }
    const auto global{readMap(reader, error)};
    if (!global) return std::nullopt;
    const auto unsigned_it{global->find(QByteArray(1, '\0'))};
    if (unsigned_it == global->end()) {
        error = QStringLiteral("PSBTv2 is not supported; a PSBTv0 unsigned transaction is required");
        return std::nullopt;
    }
    const auto counts{transactionCounts(unsigned_it->second, error)};
    if (!counts) return std::nullopt;

    PsbtDocument result;
    result.raw = bytes;
    result.unsigned_transaction = unsigned_it->second;
    result.global = *global;
    result.inputs.reserve(counts->first);
    result.outputs.reserve(counts->second);
    for (std::size_t i{0}; i < counts->first; ++i) {
        auto map{readMap(reader, error)};
        if (!map) return std::nullopt;
        result.inputs.push_back(std::move(*map));
    }
    for (std::size_t i{0}; i < counts->second; ++i) {
        auto map{readMap(reader, error)};
        if (!map) return std::nullopt;
        result.outputs.push_back(std::move(*map));
    }
    if (!reader.atEnd()) {
        error = QStringLiteral("PSBT contains trailing maps or bytes");
        return std::nullopt;
    }
    return result;
}

bool PsbtDocument::containsFingerprint(const QByteArray& fingerprint) const
{
    if (fingerprint.size() != 4) return false;
    for (const PsbtMap& input : inputs) {
        for (const auto& [key, value] : input) {
            if (key.isEmpty()) continue;
            const unsigned char type{static_cast<unsigned char>(key.at(0))};
            if (type == 0x06U && value.size() >= 4 && value.left(4) == fingerprint) return true;
            if (type == 0x16U) {
                QString error;
                Reader reader{value};
                const auto leaf_count{reader.compactSize(error)};
                if (!leaf_count || *leaf_count > 128U) continue;
                const std::uint64_t prefix_size{*leaf_count * 32U};
                if (prefix_size <= static_cast<std::uint64_t>(std::numeric_limits<qsizetype>::max()) &&
                    reader.take(static_cast<qsizetype>(prefix_size), error)) {
                    const auto fp{reader.take(4, error)};
                    if (fp && *fp == fingerprint) return true;
                }
            }
        }
    }
    return false;
}

SignedPsbtValidation validateSignedPsbt(
    const PsbtDocument& original, const PsbtDocument& candidate, const QByteArray& fingerprint)
{
    if (original.unsigned_transaction != candidate.unsigned_transaction) {
        return {false, false, QStringLiteral("Signed QR changed the unsigned transaction")};
    }
    if (original.inputs.size() != candidate.inputs.size() || original.outputs.size() != candidate.outputs.size()) {
        return {false, false, QStringLiteral("Signed QR changed PSBT map counts")};
    }
    if (!original.containsFingerprint(fingerprint) || !candidate.containsFingerprint(fingerprint)) {
        return {false, false, QStringLiteral("PSBT does not contain the enrolled signer fingerprint")};
    }
    if (original.global != candidate.global) {
        return {false, false, QStringLiteral("Signed QR removed or changed global PSBT metadata")};
    }
    bool added_signature{false};
    for (std::size_t i{0}; i < original.inputs.size(); ++i) {
        if (!mapPreserved(original.inputs[i], candidate.inputs[i])) {
            return {false, false, QStringLiteral("Signed QR removed or changed input PSBT metadata")};
        }
        if (!onlyAddsSignatures(original.inputs[i], candidate.inputs[i])) {
            return {false, false, QStringLiteral("Signed QR added unexpected input PSBT metadata")};
        }
        added_signature |= hasAddedSignature(original.inputs[i], candidate.inputs[i]);
    }
    for (std::size_t i{0}; i < original.outputs.size(); ++i) {
        if (original.outputs[i] != candidate.outputs[i]) {
            return {false, false, QStringLiteral("Signed QR removed or changed output PSBT metadata")};
        }
    }
    if (!added_signature) return {false, false, QStringLiteral("Signed QR did not add a signature")};
    return {true, true, {}};
}

} // namespace hwiqr
