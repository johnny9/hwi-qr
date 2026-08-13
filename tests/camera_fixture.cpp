#include "ur_codec.h"

#include <QByteArray>
#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QFile>
#include <QString>

#include <qrencode.h>

namespace {

QByteArray accountCbor()
{
    const QByteArray pubkey{QByteArray::fromHex("020101010101010101010101010101010101010101010101010101010101010101")};
    const QByteArray chain_code(32, '\x02');
    const QCborArray path{84, QCborValue{true}, 1, QCborValue{true}, 0, QCborValue{true}};
    const QCborMap origin{{1, path}, {2, static_cast<qint64>(0xdeadbeefU)}, {3, 3}};
    const QCborMap use_info{{1, 0}, {2, 1}};
    const QCborMap hdkey{
        {3, pubkey},
        {4, chain_code},
        {5, QCborValue{QCborTag{305}, use_info}},
        {6, QCborValue{QCborTag{304}, origin}},
        {8, static_cast<qint64>(0x01020304U)},
    };
    const QCborValue output{QCborTag{404}, QCborValue{QCborTag{303}, hdkey}};
    return QCborValue{QCborMap{{1, static_cast<qint64>(0xdeadbeefU)}, {2, QCborArray{output}}}}.toCbor();
}

} // namespace

int main(int argc, char* argv[])
{
    if (argc != 2) return 2;
    hwiqr::UrEncoder encoder{QStringLiteral("crypto-account"), accountCbor(), hwiqr::MAX_QR_FRAGMENT_BYTES};
    if (!encoder.isSinglePart()) return 3;
    const QByteArray text{encoder.nextPart().toUtf8()};
    QRcode* code{QRcode_encodeString8bit(text.constData(), 0, QR_ECLEVEL_L)};
    if (code == nullptr) return 4;

    constexpr int border{4};
    constexpr int scale{10};
    const int modules{code->width + 2 * border};
    const int size{modules * scale};
    QByteArray pixels(size * size, static_cast<char>(255));
    for (int y{0}; y < code->width; ++y) {
        for (int x{0}; x < code->width; ++x) {
            if ((code->data[y * code->width + x] & 1U) == 0U) continue;
            for (int dy{0}; dy < scale; ++dy) {
                for (int dx{0}; dx < scale; ++dx) {
                    pixels[((y + border) * scale + dy) * size + (x + border) * scale + dx] = 0;
                }
            }
        }
    }
    QRcode_free(code);

    QFile output{QString::fromLocal8Bit(argv[1])};
    if (!output.open(QIODevice::WriteOnly)) return 5;
    output.write(QStringLiteral("P5\n%1 %1\n255\n").arg(size).toLatin1());
    if (output.write(pixels) != pixels.size()) return 6;
    return 0;
}
