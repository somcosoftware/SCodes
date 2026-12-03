#include <gtest/gtest.h>

#include "SBarcodeScanner.h"
#include "SBarcodeGenerator.h"
#include "SBarcodeFormat.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QVideoFrame>
#include <QVideoFrameFormat>

#include <atomic>
#include <cstring>

namespace {

// The decoder reports results through queued connections, so the tests need an event loop.
void ensureApplication()
{
    static int argc = 1;
    static char name[] = "SCodes_tests";
    static char *argv[] = {name, nullptr};
    if (!QCoreApplication::instance()) {
        new QCoreApplication(argc, argv);
    }
}

QImage generateBarcode(SCodes::SBarcodeFormat format, const QString &text)
{
    SBarcodeGenerator gen;
    gen.setFormat(format);
    if (!gen.generate(text)) {
        return {};
    }
    QImage image(gen.generatedFilePath());
    QFile::remove(gen.generatedFilePath());
    return image;
}

QVideoFrame toVideoFrame(const QImage &source)
{
    const QImage image = source.convertToFormat(QImage::Format_RGBX8888);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
    return QVideoFrame(image);
#else
    QVideoFrame frame(QVideoFrameFormat(image.size(), QVideoFrameFormat::Format_RGBX8888));
    frame.map(QVideoFrame::WriteOnly);
    for (int y = 0; y < image.height(); ++y) {
        std::memcpy(frame.bits(0) + y * frame.bytesPerLine(0), image.constScanLine(y), image.width() * 4);
    }
    frame.unmap();
    return frame;
#endif
}

struct ScanResult
{
    QString captured;
    int decodeRuns = 0;
};

// Feeds the same frame until something is captured or the decoder has run minRuns times without a result.
ScanResult scan(SBarcodeScanner &scanner, const QImage &image, int minRuns = 3)
{
    ScanResult result;
    std::atomic<int> runs{0};

    auto capturedConnection = QObject::connect(&scanner, &SBarcodeScanner::capturedChanged,
                                               [&](const QString &text) { result.captured = text; });
    auto decodingConnection = QObject::connect(scanner.getDecoder(), &SBarcodeDecoder::isDecodingChanged,
                                               scanner.getDecoder(), [&](bool decoding) { if (decoding) ++runs; },
                                               Qt::DirectConnection);

    QElapsedTimer timer;
    timer.start();
    while (result.captured.isEmpty() && runs < minRuns && timer.elapsed() < 10000) {
        // A fresh frame each time, the sink does not re-emit a frame it already holds.
        scanner.setVideoFrame(toVideoFrame(image));
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    // Let a result from the last decode reach the scanner before reporting.
    QElapsedTimer drain;
    drain.start();
    while (result.captured.isEmpty() && drain.elapsed() < 200) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }

    QObject::disconnect(capturedConnection);
    QObject::disconnect(decodingConnection);
    result.decodeRuns = runs;
    return result;
}

} // namespace

TEST(SBarcodeScanner, FormatDefaultsToAllFormats)
{
    ensureApplication();
    SBarcodeScanner scanner;
    EXPECT_EQ(scanner.format(), SCodes::SBarcodeFormats(SCodes::SBarcodeFormat::Any));
}

TEST(SBarcodeScanner, FormatIsWritableQmlProperty)
{
    ensureApplication();
    SBarcodeScanner scanner;
    int notifications = 0;
    QObject::connect(&scanner, &SBarcodeScanner::formatChanged, [&]() { ++notifications; });

    const SCodes::SBarcodeFormats oneD{SCodes::SBarcodeFormat::OneDCodes};
    EXPECT_TRUE(scanner.setProperty("format", QVariant::fromValue(oneD)));
    EXPECT_EQ(scanner.format(), oneD);
    EXPECT_EQ(scanner.property("format").value<SCodes::SBarcodeFormats>(), oneD);
    EXPECT_EQ(notifications, 1);

    scanner.setFormat(oneD);
    EXPECT_EQ(notifications, 1);
}

TEST(SBarcodeScanner, DefaultFormatScansLinearAndMatrixCodes)
{
    ensureApplication();
    const auto ean = generateBarcode(SCodes::SBarcodeFormat::EAN13, "5901234123457");
    ASSERT_FALSE(ean.isNull());
    SBarcodeScanner eanScanner;
    EXPECT_EQ(scan(eanScanner, ean).captured, "5901234123457");

    const auto qr = generateBarcode(SCodes::SBarcodeFormat::QRCode, "https://github.com/somcosoftware/scodes");
    ASSERT_FALSE(qr.isNull());
    SBarcodeScanner qrScanner;
    EXPECT_EQ(scan(qrScanner, qr).captured, "https://github.com/somcosoftware/scodes");
}

TEST(SBarcodeScanner, IgnoresFormatsOutsideSelection)
{
    ensureApplication();
    SBarcodeScanner scanner;
    scanner.setFormat(SCodes::SBarcodeFormat::QRCode);

    const auto ean = generateBarcode(SCodes::SBarcodeFormat::EAN13, "5901234123457");
    ASSERT_FALSE(ean.isNull());
    const auto result = scan(scanner, ean);
    EXPECT_GE(result.decodeRuns, 3);
    EXPECT_TRUE(result.captured.isEmpty()) << result.captured.toStdString();
}

TEST(SBarcodeScanner, ScansFormatsInsideSelection)
{
    ensureApplication();
    const SCodes::SBarcodeFormats selection = SCodes::SBarcodeFormat::EAN13 | SCodes::SBarcodeFormat::QRCode;

    const auto ean = generateBarcode(SCodes::SBarcodeFormat::EAN13, "5901234123457");
    ASSERT_FALSE(ean.isNull());
    SBarcodeScanner eanScanner;
    eanScanner.setFormat(selection);
    EXPECT_EQ(scan(eanScanner, ean).captured, "5901234123457");

    const auto qr = generateBarcode(SCodes::SBarcodeFormat::QRCode, "selected format");
    ASSERT_FALSE(qr.isNull());
    SBarcodeScanner qrScanner;
    qrScanner.setFormat(selection);
    EXPECT_EQ(scan(qrScanner, qr).captured, "selected format");
}
