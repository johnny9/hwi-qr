#include "qr_dialog.h"

#include <QApplication>
#include <QCamera>
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0) && QT_CONFIG(permissions)
#include <QPermissions>
#endif
#include <QCameraDevice>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QImage>
#include <QLabel>
#include <QMediaCaptureSession>
#include <QMediaDevices>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QVideoFrame>
#include <QVideoSink>
#include <QtConcurrentRun>

#include <ZXing/Barcode.h>
#include <ZXing/BarcodeFormat.h>
#include <ZXing/ImageView.h>
#include <ZXing/ReadBarcode.h>
#include <ZXing/ReaderOptions.h>

#include <qrencode.h>

#include <utility>

namespace hwiqr {
namespace {

QImage renderQr(const QString& text)
{
    const QByteArray utf8{text.toUtf8()};
    QRcode* code{QRcode_encodeString8bit(utf8.constData(), 0, QR_ECLEVEL_L)};
    if (code == nullptr) return {};
    constexpr int border{4};
    QImage image{code->width + border * 2, code->width + border * 2, QImage::Format_RGB32};
    image.fill(Qt::white);
    const unsigned char* pixel{code->data};
    for (int y{0}; y < code->width; ++y) {
        for (int x{0}; x < code->width; ++x) {
            if ((*pixel++ & 1U) != 0U) image.setPixelColor(x + border, y + border, Qt::black);
        }
    }
    QRcode_free(code);
    return image;
}

} // namespace

class ScanDialog::Impl {
public:
    Impl(ScanDialog* dialog, QString type)
        : decoder{std::move(type)}, capture_session{dialog}, video_sink{dialog}, watcher{dialog}
    {
    }

    UrDecoder decoder;
    QByteArray cbor;
    QLabel* preview{};
    QLabel* status{};
    QComboBox* camera_selector{};
    QProgressBar* progress{};
    QMediaCaptureSession capture_session;
    QVideoSink video_sink;
    QFutureWatcher<QString> watcher;
    QCamera* camera{};
    QList<QCameraDevice> devices;
    QSet<QString> seen_parts;
};

ScanDialog::ScanDialog(QString expected_type, QString title, QString instructions, QWidget* parent)
    : QDialog{parent}, m_impl{std::make_unique<Impl>(this, std::move(expected_type))}
{
    setWindowTitle(std::move(title));
    resize(720, 600);
    auto* explanation{new QLabel{std::move(instructions), this}};
    explanation->setWordWrap(true);
    m_impl->camera_selector = new QComboBox{this};
    m_impl->preview = new QLabel{tr("Waiting for camera…"), this};
    m_impl->preview->setAlignment(Qt::AlignCenter);
    m_impl->preview->setMinimumSize(640, 360);
    m_impl->preview->setStyleSheet(QStringLiteral("QLabel { background: #202020; color: white; }"));
    m_impl->progress = new QProgressBar{this};
    m_impl->progress->setRange(0, 100);
    m_impl->status = new QLabel{tr("Point the camera at the QR code."), this};
    auto* reset{new QPushButton{tr("Reset scan"), this}};
    auto* buttons{new QDialogButtonBox{QDialogButtonBox::Cancel, this}};

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(reset, &QPushButton::clicked, this, [this] { resetDecoder(); });
    connect(m_impl->camera_selector, &QComboBox::currentIndexChanged, this, [this](int index) { selectCamera(index); });
    connect(&m_impl->video_sink, &QVideoSink::videoFrameChanged, this, [this](const QVideoFrame& frame) { processFrame(frame); });
    connect(&m_impl->watcher, &QFutureWatcher<QString>::finished, this, [this] { processText(m_impl->watcher.result()); });

    auto* layout{new QVBoxLayout{this}};
    layout->addWidget(explanation);
    layout->addWidget(m_impl->camera_selector);
    layout->addWidget(m_impl->preview, 1);
    layout->addWidget(m_impl->progress);
    layout->addWidget(m_impl->status);
    layout->addWidget(reset);
    layout->addWidget(buttons);
    m_impl->capture_session.setVideoSink(&m_impl->video_sink);
    QTimer::singleShot(0, this, [this] { requestCameraPermission(); });
}

ScanDialog::~ScanDialog()
{
    if (m_impl->camera != nullptr) m_impl->camera->stop();
    if (m_impl->watcher.isRunning()) m_impl->watcher.waitForFinished();
}

const QByteArray& ScanDialog::cbor() const { return m_impl->cbor; }

void ScanDialog::requestCameraPermission()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0) && QT_CONFIG(permissions)
    const QCameraPermission permission;
    switch (qApp->checkPermission(permission)) {
    case Qt::PermissionStatus::Undetermined:
        qApp->requestPermission(permission, this, [this](const QPermission& result) {
            if (result.status() == Qt::PermissionStatus::Granted) startCamera();
            else m_impl->status->setText(tr("Camera permission was denied."));
        });
        break;
    case Qt::PermissionStatus::Granted: startCamera(); break;
    case Qt::PermissionStatus::Denied: m_impl->status->setText(tr("Camera permission was denied.")); break;
    }
#else
    startCamera();
#endif
}

void ScanDialog::startCamera()
{
    m_impl->devices = QMediaDevices::videoInputs();
    if (m_impl->devices.empty()) {
        m_impl->preview->setText(tr("No camera was found."));
        m_impl->status->setText(tr("Connect a camera and reopen this window."));
        return;
    }
    const QSignalBlocker blocker{m_impl->camera_selector};
    for (const QCameraDevice& device : m_impl->devices) m_impl->camera_selector->addItem(device.description());
    int selected_index{0};
    const QByteArray requested_id{qgetenv("HWI_QR_CAMERA_ID")};
    if (!requested_id.isEmpty()) {
        selected_index = -1;
        for (int index{0}; index < m_impl->devices.size(); ++index) {
            if (m_impl->devices.at(index).id() == requested_id) {
                selected_index = index;
                break;
            }
        }
        if (selected_index < 0) {
            m_impl->preview->setText(tr("Requested camera was not found."));
            m_impl->status->setText(tr("Camera %1 is unavailable.").arg(QString::fromUtf8(requested_id)));
            return;
        }
    }
    m_impl->camera_selector->setCurrentIndex(selected_index);
    selectCamera(selected_index);
}

void ScanDialog::selectCamera(int index)
{
    if (index < 0 || index >= m_impl->devices.size()) return;
    if (m_impl->camera != nullptr) {
        m_impl->camera->stop();
        m_impl->camera->deleteLater();
    }
    const QCameraDevice& device{m_impl->devices.at(index)};
    m_impl->camera = new QCamera{device, this};
    QCameraFormat preferred_format;
    constexpr qint64 target_pixel_count{1280 * 720};
    qint64 preferred_distance{};
    for (const QCameraFormat& format : device.videoFormats()) {
        if (format.pixelFormat() == QVideoFrameFormat::Format_Jpeg ||
            format.pixelFormat() == QVideoFrameFormat::Format_Invalid) {
            continue;
        }
        const QSize resolution{format.resolution()};
        const qint64 pixel_count{static_cast<qint64>(resolution.width()) * resolution.height()};
        const qint64 distance{pixel_count > target_pixel_count ? pixel_count - target_pixel_count
                                                               : target_pixel_count - pixel_count};
        if (preferred_format.isNull() || distance < preferred_distance ||
            (distance == preferred_distance && format.maxFrameRate() > preferred_format.maxFrameRate())) {
            preferred_format = format;
            preferred_distance = distance;
        }
    }
    if (!preferred_format.isNull()) m_impl->camera->setCameraFormat(preferred_format);
    connect(m_impl->camera, &QCamera::errorOccurred, this,
            [this](QCamera::Error, const QString& error) { m_impl->status->setText(tr("Camera error: %1").arg(error)); });
    m_impl->capture_session.setCamera(m_impl->camera);
    m_impl->camera->start();
}

void ScanDialog::processFrame(const QVideoFrame& frame)
{
    QImage image{frame.toImage()};
    if (image.isNull()) return;
    m_impl->preview->setPixmap(QPixmap::fromImage(image).scaled(m_impl->preview->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    if (m_impl->watcher.isRunning()) return;
    image.convertTo(QImage::Format_Grayscale8);
    m_impl->watcher.setFuture(QtConcurrent::run([image = std::move(image)] {
        ZXing::ReaderOptions options;
        options.setFormats(ZXing::BarcodeFormat::QRCode);
        options.setTryHarder(true);
        options.setTryDownscale(true);
        const auto stride{static_cast<int>(image.bytesPerLine())};
        const ZXing::Barcode barcode{ZXing::ReadBarcode(
            ZXing::ImageView{image.bits(), image.width(), image.height(), ZXing::ImageFormat::Lum, stride}, options)};
        return barcode.isValid() ? QString::fromStdString(barcode.text()) : QString{};
    }));
}

void ScanDialog::processText(const QString& text)
{
    const QString part{text.trimmed()};
    if (part.isEmpty()) return;
    if (!part.startsWith(QLatin1String("ur:"), Qt::CaseInsensitive)) {
        m_impl->status->setText(tr("A QR code was decoded, but it is not a BC-UR account QR."));
        return;
    }
    if (m_impl->seen_parts.size() >= static_cast<qsizetype>(MAX_QR_PARTS)) resetDecoder();
    if (m_impl->seen_parts.contains(part)) return;
    m_impl->seen_parts.insert(part);
    switch (m_impl->decoder.receivePart(part)) {
    case UrDecoder::Result::Invalid:
        m_impl->status->setText(tr("This QR is invalid or has the wrong UR type."));
        break;
    case UrDecoder::Result::Progress:
        m_impl->progress->setValue(m_impl->decoder.progress());
        m_impl->status->setText(tr("Collecting animated QR frames… %1%").arg(m_impl->decoder.progress()));
        break;
    case UrDecoder::Result::Complete:
        m_impl->cbor = m_impl->decoder.cbor();
        m_impl->progress->setValue(100);
        if (m_impl->camera != nullptr) m_impl->camera->stop();
        accept();
        break;
    }
}

void ScanDialog::resetDecoder()
{
    m_impl->decoder.reset();
    m_impl->seen_parts.clear();
    m_impl->progress->setValue(0);
    m_impl->status->setText(tr("Point the camera at the QR code."));
}

class DisplayDialog::Impl {
public:
    explicit Impl(const QByteArray& psbt, QObject* parent)
        : encoder{QStringLiteral("crypto-psbt"), encodeByteStringCbor(psbt)}, timer{parent}
    {
    }
    UrEncoder encoder;
    QLabel* image{};
    QLabel* progress{};
    QTimer timer;
};

DisplayDialog::DisplayDialog(const QByteArray& psbt, QWidget* parent)
    : QDialog{parent}, m_impl{std::make_unique<Impl>(psbt, this)}
{
    setWindowTitle(tr("Unsigned PSBT QR"));
    resize(620, 700);
    auto* explanation{new QLabel{tr("Scan this animated crypto-psbt with the air-gapped signer. Confirm the transaction on the device, then choose Scan signed transaction."), this}};
    explanation->setWordWrap(true);
    m_impl->image = new QLabel{this};
    m_impl->image->setAlignment(Qt::AlignCenter);
    m_impl->progress = new QLabel{this};
    m_impl->progress->setAlignment(Qt::AlignCenter);
    auto* buttons{new QDialogButtonBox{QDialogButtonBox::Cancel, this}};
    auto* scan{buttons->addButton(tr("Scan signed transaction"), QDialogButtonBox::AcceptRole)};
    connect(scan, &QPushButton::clicked, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(&m_impl->timer, &QTimer::timeout, this, [this] { showNextPart(); });
    auto* layout{new QVBoxLayout{this}};
    layout->addWidget(explanation);
    layout->addWidget(m_impl->image, 1);
    layout->addWidget(m_impl->progress);
    layout->addWidget(buttons);
    showNextPart();
    if (!m_impl->encoder.isSinglePart()) m_impl->timer.start(250);
}

DisplayDialog::~DisplayDialog() = default;

void DisplayDialog::showNextPart()
{
    const QImage image{renderQr(m_impl->encoder.nextPart())};
    if (image.isNull()) {
        m_impl->timer.stop();
        m_impl->progress->setText(tr("Unable to render QR frame."));
        return;
    }
    m_impl->image->setPixmap(QPixmap::fromImage(image.scaled(520, 520, Qt::KeepAspectRatio, Qt::FastTransformation)));
    if (m_impl->encoder.isSinglePart()) m_impl->progress->setText(tr("Single QR frame"));
    else m_impl->progress->setText(tr("Frame %1 · collect at least %2 distinct frames")
                                       .arg(m_impl->encoder.sequenceNumber())
                                       .arg(m_impl->encoder.sequenceLength()));
}

} // namespace hwiqr
