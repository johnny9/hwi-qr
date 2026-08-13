#pragma once

#include <QByteArray>
#include <QString>

#include <cstddef>
#include <memory>
#include <optional>

namespace hwiqr {

inline constexpr std::size_t MAX_QR_PAYLOAD_BYTES{10U * 1024U * 1024U};
inline constexpr std::size_t MAX_UR_CBOR_BYTES{MAX_QR_PAYLOAD_BYTES + 9U};
inline constexpr std::size_t MAX_QR_PARTS{4096U};
inline constexpr std::size_t MAX_QR_FRAGMENT_BYTES{4096U};

class UrEncoder {
public:
    UrEncoder(QString type, const QByteArray& cbor, std::size_t fragment_length = 100);
    ~UrEncoder();
    UrEncoder(const UrEncoder&) = delete;
    UrEncoder& operator=(const UrEncoder&) = delete;

    [[nodiscard]] QString nextPart();
    [[nodiscard]] std::size_t sequenceLength() const;
    [[nodiscard]] std::size_t sequenceNumber() const;
    [[nodiscard]] bool isSinglePart() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

class UrDecoder {
public:
    enum class Result { Invalid, Progress, Complete };

    explicit UrDecoder(QString expected_type);
    ~UrDecoder();
    UrDecoder(const UrDecoder&) = delete;
    UrDecoder& operator=(const UrDecoder&) = delete;

    Result receivePart(const QString& part);
    [[nodiscard]] int progress() const;
    [[nodiscard]] const QByteArray& cbor() const;
    void reset();

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
};

[[nodiscard]] QByteArray encodeByteStringCbor(const QByteArray& bytes);
[[nodiscard]] std::optional<QByteArray> decodeByteStringCbor(const QByteArray& cbor);

} // namespace hwiqr
