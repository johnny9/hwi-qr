#include "descriptor.h"

#include <array>
#include <cstdint>
#include <string_view>

namespace hwiqr {
namespace {

std::uint64_t polyMod(std::uint64_t checksum, int value)
{
    constexpr std::uint64_t LOW_BITS_MASK{0x7ffffffffU};
    const std::uint8_t top{static_cast<std::uint8_t>(checksum >> 35U)};
    checksum = ((checksum & LOW_BITS_MASK) << 5U) ^ static_cast<std::uint64_t>(value);
    if ((top & 1U) != 0U) checksum ^= 0xf5dee51989ULL;
    if ((top & 2U) != 0U) checksum ^= 0xa9fdca3312ULL;
    if ((top & 4U) != 0U) checksum ^= 0x1bab10e32dULL;
    if ((top & 8U) != 0U) checksum ^= 0x3706b1677aULL;
    if ((top & 16U) != 0U) checksum ^= 0x644d626ffdULL;
    return checksum;
}

} // namespace

QString descriptorChecksum(const QString& descriptor)
{
    static constexpr std::string_view INPUT_CHARSET{
        "0123456789()[],'/*abcdefgh@:$%{}"
        "IJKLMNOPQRSTUVWXYZ&+-.;<=>?!^_|~"
        "ijklmnopqrstuvwxyzABCDEFGH`#\"\\ "};
    static constexpr std::string_view CHECKSUM_CHARSET{"qpzry9x8gf2tvdw0s3jn54khce6mua7l"};

    std::uint64_t checksum{1};
    int cls{0};
    int class_count{0};
    const QByteArray bytes{descriptor.toLatin1()};
    for (const char character : bytes) {
        const auto position{INPUT_CHARSET.find(character)};
        if (position == std::string_view::npos) return {};
        checksum = polyMod(checksum, static_cast<int>(position & 31U));
        cls = cls * 3 + static_cast<int>(position >> 5U);
        if (++class_count == 3) {
            checksum = polyMod(checksum, cls);
            cls = 0;
            class_count = 0;
        }
    }
    if (class_count > 0) checksum = polyMod(checksum, cls);
    for (int i{0}; i < 8; ++i) checksum = polyMod(checksum, 0);
    checksum ^= 1U;

    QString result;
    result.reserve(8);
    for (int i{0}; i < 8; ++i) {
        result.append(QLatin1Char(CHECKSUM_CHARSET[(checksum >> (5U * static_cast<unsigned int>(7 - i))) & 31U]));
    }
    return result;
}

QString descriptorFor(const AccountRecord& account, bool internal)
{
    const std::uint32_t coin{account.network == Network::Main ? 0U : 1U};
    const QString bare{QStringLiteral("wpkh([%1/84h/%2h/0h]%3/%4/*)")
                           .arg(account.fingerprintHex())
                           .arg(coin)
                           .arg(account.accountXpub())
                           .arg(internal ? 1 : 0)};
    return bare + QLatin1Char('#') + descriptorChecksum(bare);
}

} // namespace hwiqr
