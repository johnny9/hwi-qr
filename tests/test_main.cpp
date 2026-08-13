#include "account.h"
#include "descriptor.h"
#include "profile_store.h"
#include "psbt.h"
#include "ur_codec.h"

#include <QDir>
#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QTemporaryDir>
#include <QTest>

using namespace hwiqr;

namespace {

QByteArray accountCbor(bool include_other_output = false)
{
    const QByteArray pubkey{QByteArray::fromHex("020101010101010101010101010101010101010101010101010101010101010101")};
    const QByteArray chain_code(32, '\x02');
    QCborArray path;
    path.append(84);
    path.append(QCborValue{true});
    path.append(1);
    path.append(QCborValue{true});
    path.append(0);
    path.append(QCborValue{true});
    const QCborMap origin{{1, QCborValue(path)}, {2, static_cast<qint64>(0xdeadbeefU)}, {3, 3}};
    const QCborMap use_info{{1, 0}, {2, 1}};
    const QCborMap hdkey{
        {3, pubkey},
        {4, chain_code},
        {5, QCborValue{QCborTag{305}, use_info}},
        {6, QCborValue{QCborTag{304}, origin}},
        {8, static_cast<qint64>(0x01020304U)},
    };
    const QCborValue output{QCborTag{404}, QCborValue{QCborTag{303}, hdkey}};
    QCborArray outputs;
    if (include_other_output) outputs.append(QCborValue{QCborTag{403}, QCborValue{QCborTag{303}, hdkey}});
    outputs.append(output);
    return QCborValue{QCborMap{{1, static_cast<qint64>(0xdeadbeefU)}, {2, QCborValue(outputs)}}}.toCbor();
}

void appendCompact(QByteArray& bytes, std::uint64_t value)
{
    Q_ASSERT(value < 253U);
    bytes.append(static_cast<char>(value));
}

void appendEntry(QByteArray& bytes, const QByteArray& key, const QByteArray& value)
{
    appendCompact(bytes, static_cast<std::uint64_t>(key.size()));
    bytes.append(key);
    appendCompact(bytes, static_cast<std::uint64_t>(value.size()));
    bytes.append(value);
}

QByteArray unsignedTransaction()
{
    QByteArray tx{QByteArray::fromHex("02000000")};
    tx.append('\x01');
    tx.append(QByteArray(32, '\0'));
    tx.append(QByteArray::fromHex("ffffffff"));
    tx.append('\0');
    tx.append(QByteArray::fromHex("ffffffff"));
    tx.append('\x01');
    tx.append(QByteArray(8, '\0'));
    tx.append('\0');
    tx.append(QByteArray(4, '\0'));
    return tx;
}

QByteArray psbt(bool add_signature = false, bool change_transaction = false, bool add_unknown = false)
{
    QByteArray transaction{unsignedTransaction()};
    if (change_transaction) transaction[transaction.size() - 13] = '\x01';
    QByteArray result{QByteArray::fromHex("70736274ff")};
    appendEntry(result, QByteArray(1, '\0'), transaction);
    result.append('\0');

    const QByteArray pubkey{QByteArray::fromHex("020101010101010101010101010101010101010101010101010101010101010101")};
    QByteArray derivation{QByteArray::fromHex("deadbeef")};
    derivation.append(QByteArray::fromHex("540000800100008000000080"));
    appendEntry(result, QByteArray(1, '\x06') + pubkey, derivation);
    if (add_signature) appendEntry(result, QByteArray(1, '\x02') + pubkey, QByteArray::fromHex("300101"));
    if (add_unknown) appendEntry(result, QByteArray(1, '\xfc') + QByteArray{"unexpected"}, QByteArray{"data"});
    result.append('\0');
    result.append('\0');
    return result;
}

} // namespace

class HwiQrTests : public QObject {
    Q_OBJECT

private slots:
    void parsesJadeStyleAccount()
    {
        QString error;
        const auto account{AccountRecord::fromCryptoAccountCbor(accountCbor(), error)};
        QVERIFY2(account.has_value(), qPrintable(error));
        QCOMPARE(account->fingerprintHex(), QStringLiteral("deadbeef"));
        QCOMPARE(account->network, Network::Test);
        QCOMPARE(account->path.size(), std::size_t{3});
        QVERIFY(account->accountXpub().startsWith(QStringLiteral("tpub")));
        QCOMPARE(account->commitment().size(), 32);
    }

    void selectsNativeSegwitFromMultiOutputAccount()
    {
        QString error;
        const auto account{AccountRecord::fromCryptoAccountCbor(accountCbor(true), error)};
        QVERIFY2(account.has_value(), qPrintable(error));
        QCOMPARE(account->fingerprintHex(), QStringLiteral("deadbeef"));
    }

    void rejectsWrongAccountPolicy()
    {
        QCborValue value{QCborValue::fromCbor(accountCbor())};
        QCborMap root{value.toMap()};
        QCborValue output{root.value(2).toArray().at(0)};
        QCborValue hdkey{output.taggedValue().taggedValue()};
        QCborMap hdmap{hdkey.toMap()};
        QCborMap origin{hdmap.value(6).taggedValue().toMap()};
        QCborArray path;
        path.append(49);
        path.append(QCborValue{true});
        path.append(1);
        path.append(QCborValue{true});
        path.append(0);
        path.append(QCborValue{true});
        origin[1] = QCborValue(path);
        hdmap[6] = QCborValue{QCborTag{304}, origin};
        output = QCborValue{QCborTag{404}, QCborValue{QCborTag{303}, hdmap}};
        root[2] = QCborArray{output};
        QString error;
        QVERIFY(!AccountRecord::fromCryptoAccountCbor(QCborValue{root}.toCbor(), error));
        QVERIFY(error.contains(QStringLiteral("m/84")));
    }

    void matchesUpstreamDescriptorChecksum()
    {
        const QString descriptor{QStringLiteral("wpkh([00000001/84h/1h/0h]tpubD6NzVbkrYhZ4WaWSyoBvQwbpLkojyoTZPRsgXELWz3Popb3qkjcJyJUGLnL4qHHoQvao8ESaAstxYSnhyswJ76uZPStJRJCTKvosUCJZL5B/0/0)")};
        QCOMPARE(descriptorChecksum(descriptor), QStringLiteral("gn4svwrz"));
    }

    void urRoundTrip()
    {
        const QByteArray payload(2048, '\x42');
        UrEncoder encoder{QStringLiteral("crypto-psbt"), encodeByteStringCbor(payload), 30};
        UrDecoder decoder{QStringLiteral("crypto-psbt")};
        UrDecoder::Result result{UrDecoder::Result::Progress};
        for (int i{0}; i < 5000 && result != UrDecoder::Result::Complete; ++i) result = decoder.receivePart(encoder.nextPart());
        QCOMPARE(result, UrDecoder::Result::Complete);
        const auto decoded{decodeByteStringCbor(decoder.cbor())};
        QVERIFY(decoded.has_value());
        QCOMPARE(*decoded, payload);
    }

    void parsesAndValidatesSignedPsbt()
    {
        QString error;
        const auto original{PsbtDocument::parse(psbt(), error)};
        QVERIFY2(original.has_value(), qPrintable(error));
        QVERIFY(original->containsFingerprint(QByteArray::fromHex("deadbeef")));
        const auto candidate{PsbtDocument::parse(psbt(true), error)};
        QVERIFY2(candidate.has_value(), qPrintable(error));
        const auto validation{validateSignedPsbt(*original, *candidate, QByteArray::fromHex("deadbeef"))};
        QVERIFY2(validation.valid, qPrintable(validation.error));
        QVERIFY(validation.signed_inputs);
    }

    void rejectsTransactionSubstitution()
    {
        QString error;
        const auto original{PsbtDocument::parse(psbt(), error)};
        const auto candidate{PsbtDocument::parse(psbt(true, true), error)};
        QVERIFY(original.has_value());
        QVERIFY(candidate.has_value());
        const auto validation{validateSignedPsbt(*original, *candidate, QByteArray::fromHex("deadbeef"))};
        QVERIFY(!validation.valid);
        QVERIFY(validation.error.contains(QStringLiteral("unsigned transaction")));
    }

    void rejectsNoNewSignature()
    {
        QString error;
        const auto original{PsbtDocument::parse(psbt(), error)};
        QVERIFY(original.has_value());
        const auto validation{validateSignedPsbt(*original, *original, QByteArray::fromHex("deadbeef"))};
        QVERIFY(!validation.valid);
        QVERIFY(validation.error.contains(QStringLiteral("did not add")));
    }

    void rejectsUnexpectedSignedPsbtMetadata()
    {
        QString error;
        const auto original{PsbtDocument::parse(psbt(), error)};
        const auto candidate{PsbtDocument::parse(psbt(true, false, true), error)};
        QVERIFY(original.has_value());
        QVERIFY(candidate.has_value());
        const auto validation{validateSignedPsbt(*original, *candidate, QByteArray::fromHex("deadbeef"))};
        QVERIFY(!validation.valid);
        QVERIFY(validation.error.contains(QStringLiteral("unexpected input")));
    }

    void storesNoXpubInDurableProfile()
    {
        QTemporaryDir config;
        QTemporaryDir runtime;
        QVERIFY(config.isValid());
        QVERIFY(runtime.isValid());
        QString error;
        const auto account{AccountRecord::fromCryptoAccountCbor(accountCbor(), error)};
        QVERIFY(account.has_value());
        ProfileStore store{config.path(), runtime.path()};
        QVERIFY2(store.saveEnrollment(*account, accountCbor(), error), qPrintable(error));
        QFile profile{store.profilePath()};
        QVERIFY(profile.open(QIODevice::ReadOnly));
        const QByteArray durable{profile.readAll()};
        QVERIFY(!durable.contains(account->accountXpub().toLatin1()));
        QVERIFY(!durable.contains("wpkh("));
        const auto loaded{store.load(error)};
        QVERIFY(loaded.has_value());
        const auto pending{store.takePending(*loaded, error)};
        QVERIFY2(pending.has_value(), qPrintable(error));
        QCOMPARE(*pending, accountCbor());
        QVERIFY(!QFileInfo::exists(store.pendingPath(account->fingerprintHex())));
    }
};

QTEST_GUILESS_MAIN(HwiQrTests)
#include "test_main.moc"
