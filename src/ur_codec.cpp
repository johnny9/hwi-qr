#include "ur_codec.h"

#include <bc-ur/cbor-lite.hpp>
#include <bc-ur/ur-decoder.hpp>
#include <bc-ur/ur-encoder.hpp>
#include <bc-ur/ur.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace hwiqr {

class UrEncoder::Impl {
public:
    Impl(const QString& type, const QByteArray& cbor, std::size_t fragment_length)
    {
        if (type.isEmpty() || cbor.isEmpty() || cbor.size() > static_cast<qsizetype>(MAX_UR_CBOR_BYTES) ||
            fragment_length == 0 || fragment_length > MAX_QR_FRAGMENT_BYTES) {
            throw std::invalid_argument{"Invalid UR payload or fragment size"};
        }
        const ur::ByteVector payload(cbor.begin(), cbor.end());
        const std::size_t minimum{std::min({std::size_t{10}, payload.size(), fragment_length})};
        encoder = std::make_unique<ur::UREncoder>(ur::UR{type.toStdString(), payload}, fragment_length, 0, minimum);
        if (encoder->seq_len() == 0 || encoder->seq_len() > MAX_QR_PARTS) {
            throw std::invalid_argument{"UR requires too many QR frames"};
        }
    }
    std::unique_ptr<ur::UREncoder> encoder;
};

UrEncoder::UrEncoder(QString type, const QByteArray& cbor, std::size_t fragment_length)
    : m_impl{std::make_unique<Impl>(type, cbor, fragment_length)}
{
}
UrEncoder::~UrEncoder() = default;

QString UrEncoder::nextPart()
{
    return QString::fromStdString(m_impl->encoder->next_part()).toUpper();
}
std::size_t UrEncoder::sequenceLength() const { return m_impl->encoder->seq_len(); }
std::size_t UrEncoder::sequenceNumber() const { return m_impl->encoder->seq_num(); }
bool UrEncoder::isSinglePart() const { return m_impl->encoder->is_single_part(); }

class UrDecoder::Impl {
public:
    explicit Impl(QString type) : expected_type{std::move(type)}, decoder{std::make_unique<ur::URDecoder>()} {}
    QString expected_type;
    std::unique_ptr<ur::URDecoder> decoder;
    QByteArray cbor;
};

UrDecoder::UrDecoder(QString expected_type) : m_impl{std::make_unique<Impl>(std::move(expected_type))} {}
UrDecoder::~UrDecoder() = default;

UrDecoder::Result UrDecoder::receivePart(const QString& part)
{
    if (part.size() > static_cast<qsizetype>(MAX_QR_FRAGMENT_BYTES * 2U + 1024U)) return Result::Invalid;
    const QString prefix{QStringLiteral("ur:") + m_impl->expected_type + QLatin1Char('/')};
    if (!part.startsWith(prefix, Qt::CaseInsensitive)) return Result::Invalid;
    if (!m_impl->decoder->receive_part(part.toStdString())) return Result::Invalid;
    if (!m_impl->decoder->is_complete()) return Result::Progress;
    if (!m_impl->decoder->is_success()) return Result::Invalid;
    const ur::UR& result{m_impl->decoder->result_ur()};
    if (QString::fromStdString(result.type()).compare(m_impl->expected_type, Qt::CaseInsensitive) != 0 ||
        result.cbor().empty() || result.cbor().size() > MAX_UR_CBOR_BYTES) {
        return Result::Invalid;
    }
    m_impl->cbor = QByteArray(reinterpret_cast<const char*>(result.cbor().data()),
                              static_cast<qsizetype>(result.cbor().size()));
    return Result::Complete;
}

int UrDecoder::progress() const
{
    if (!m_impl->cbor.isEmpty()) return 100;
    return static_cast<int>(std::lround(m_impl->decoder->estimated_percent_complete() * 100.0));
}
const QByteArray& UrDecoder::cbor() const { return m_impl->cbor; }
void UrDecoder::reset() { m_impl = std::make_unique<Impl>(m_impl->expected_type); }

QByteArray encodeByteStringCbor(const QByteArray& bytes)
{
    const ur::ByteVector input(bytes.begin(), bytes.end());
    ur::ByteVector output;
    CborLite::encodeBytes(output, input);
    return QByteArray(reinterpret_cast<const char*>(output.data()), static_cast<qsizetype>(output.size()));
}

std::optional<QByteArray> decodeByteStringCbor(const QByteArray& cbor)
{
    try {
        ur::ByteVector input(cbor.begin(), cbor.end());
        auto position{input.cbegin()};
        ur::ByteVector output;
        CborLite::decodeBytes(position, input.cend(), output);
        if (position != input.cend() || output.empty() || output.size() > MAX_QR_PAYLOAD_BYTES) return std::nullopt;
        return QByteArray(reinterpret_cast<const char*>(output.data()), static_cast<qsizetype>(output.size()));
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace hwiqr
