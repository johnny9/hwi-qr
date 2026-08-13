#pragma once

#include "ur_codec.h"

#include <QByteArray>
#include <QDialog>
#include <QString>
#include <QVideoFrame>

#include <memory>

namespace hwiqr {

class ScanDialog : public QDialog {
public:
    ScanDialog(QString expected_type, QString title, QString instructions, QWidget* parent = nullptr);
    ~ScanDialog() override;

    [[nodiscard]] const QByteArray& cbor() const;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;

    void requestCameraPermission();
    void startCamera();
    void selectCamera(int index);
    void processFrame(const QVideoFrame& frame);
    void processText(const QString& text);
    void resetDecoder();
};

class DisplayDialog : public QDialog {
public:
    explicit DisplayDialog(const QByteArray& psbt, QWidget* parent = nullptr);
    ~DisplayDialog() override;

private:
    class Impl;
    std::unique_ptr<Impl> m_impl;
    void showNextPart();
};

} // namespace hwiqr
