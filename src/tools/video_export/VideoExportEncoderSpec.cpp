#include "export/video_export/VideoExportControllerInternal.h"
#include "export/video_export/VideoExportStageMediaSource.h"
#include <QTemporaryDir>

namespace {
using namespace miacode::video_export;
using namespace miacode::video_export::detail;

bool checkProfiles()
{
    VideoRateInputs inputs;
    inputs.width = inputs.height = 1080;
    inputs.fps = 60;
    inputs.seconds = 120;
    inputs.videoFrameCount = 7200;
    inputs.audioKbps = 320;
    VideoEncodingSettings settings;
    settings.videoBitrateKbps = 6000;
    settings.sizeLimitMb = 20;
    for (auto mode : {VideoRateMode::Quality, VideoRateMode::Bitrate,
                      VideoRateMode::FileSize, VideoRateMode::CappedBitrate}) {
        settings.mode = mode;
        const auto plan = planVideoRate(settings, inputs);
        if (!plan.valid) return false;
        for (const QString& codec : QStringList{"libx264", "h264_nvenc", "hevc_qsv", "h264_amf",
                                                "h264_mf", "hevc_videotoolbox", "h264_vaapi", "mpeg4"}) {
            const auto config = configureVideoEncoder(codec, plan.control, plan);
            if (!config) return false;
            const auto args = videoEncoderOutputArgs(*config, inputs.fps);
            const auto option = [&args](const QString& name) { return args.value(args.indexOf(name) + 1); };
            const auto filter = option("-vf");
            if (option("-colorspace") != "bt709" || option("-color_primaries") != "bt709"
                || option("-color_trc") != "bt709" || option("-color_range") != "tv"
                || option("-g") != "120" || option("-c:v") != codec
                || !filter.contains("out_color_matrix=bt709") || !filter.contains("format=yuv420p")
                || !filter.contains("unsharp=") || !filter.contains("limiter=")) return false;
            if (config->needsVaapiHwUpload) {
                if (!filter.endsWith(",format=nv12,hwupload") || args.contains("-pix_fmt")) return false;
            } else if (option("-pix_fmt") != config->pixelFormat || filter.contains("hwupload")
                       || filter.endsWith(",format=nv12") != (config->pixelFormat == "nv12")) return false;
            if (plan.control == VideoRateControl::CappedBitrate
                && option("-b:v") != QString::number(plan.videoKbps) + 'k') return false;
        }
    }
    return true;
}

QByteArray run(const QString& executable, const QStringList& args, const QByteArray& input = {})
{
    QProcess process;
    process.start(executable, args);
    if (!process.waitForStarted()) return {};
    if (!input.isEmpty()) process.write(input);
    process.closeWriteChannel();
    if (!process.waitForFinished(15000) || process.exitStatus() != QProcess::NormalExit || process.exitCode()) {
        QTextStream(stderr) << process.errorString() << ' ' << process.readAllStandardError() << Qt::endl;
        return {};
    }
    return process.readAllStandardOutput();
}

// Five reference patches and alternating 1-4 pixel strokes at different block offsets.
constexpr int width = 512;
constexpr int height = 416;
QByteArray testFrame()
{
    const QRgb patches[] = {qRgb(0, 0, 0), qRgb(255, 255, 255), qRgb(255, 0, 0), qRgb(0, 255, 0),
                            qRgb(0, 0, 255), qRgb(127, 127, 127), qRgb(127, 127, 127), qRgb(127, 127, 127)};
    const int tones[][2] = {{32, 220}, {64, 192}, {16, 235}, {240, 80}, {192, 64}, {32, 128}, {128, 224}, {0, 255}};
    QImage image(width, height, QImage::Format_RGBA8888);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int offset = x % 16 - (4 + (y / 16) % 4);
            const int gray = tones[(y / 48) % 8][offset >= 0 && offset <= x / 128];
            image.setPixel(x, y, y < 32 ? patches[x / 64] : qRgb(gray, gray, gray));
        }
    }
    return QByteArray(reinterpret_cast<const char*>(image.constBits()), image.sizeInBytes());
}

bool checkUnalignedPv(const QString& ffmpeg)
{
    QTemporaryDir temp;
    if (!temp.isValid()) return false;
    const auto bytes = run(ffmpeg, {"-v", "error", "-f", "lavfi", "-i",
        "color=c=red:size=300x300:rate=30", "-frames:v", "12", "-c:v", "libx264",
        "-threads", "2", "-pix_fmt", "yuv420p", "-movflags", "frag_keyframe+empty_moov",
        "-f", "mp4", "pipe:1"});
    QFile file(temp.filePath("pv.mp4"));
    if (bytes.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size()) return false;
    file.close();
    QImage retained;
    {
        VideoExportStageMediaSource source;
        QString error;
        if (!source.open(file.fileName(), QSize(480, 480), &error)) return false;
        for (int i = 0; i < 28; ++i) {
            const auto frame = source.frameAt(i / 60.0, &error);
            if (!error.isEmpty() || frame.size() != QSize(300, 300)
                || frame.pixelColor(299, 299).red() < 200) return false;
            if (i == 0) retained = frame;
        }
        if (source.frameAt(0.0, &error).isNull()) return false;
    }
    return retained.pixelColor(299, 299).red() > 200;
}

bool checkMp4(const QString& ffmpeg)
{
    const auto config = configureVideoEncoder("libx264", VideoRateControl::ConstantQuality, VideoRatePlan{});
    QString detail;
    if (!config || !probeVideoEncoderRuntime(ffmpeg, *config, width, height, 60, &detail)) {
        QTextStream(stderr) << detail << Qt::endl;
        return false;
    }
    const auto source = testFrame();
    QStringList options = videoEncoderOutputArgs(*config, 60);
    const auto encode = [&] {
        QStringList args{"-v", "error", "-f", "rawvideo", "-s", "512x416", "-pix_fmt", "rgba",
                         "-framerate", "60", "-i", "pipe:0"};
        args << options << "-movflags" << "+frag_keyframe+empty_moov" << "-f" << "mp4" << "pipe:1";
        return run(ffmpeg, args, source);
    };
    const auto mp4 = encode();
    // MP4 nclx fields: BT.709 primaries, transfer and matrix (1 each), full_range_flag clear.
    if (!mp4.contains(QByteArray("colrnclx", 8) + QByteArray::fromHex("00010001000100"))) {
        QTextStream(stderr) << "Missing limited BT.709 MP4 colour description" << Qt::endl;
        return false;
    }
    const auto decode = [&](const QByteArray& bytes) {
        return run(ffmpeg, {"-v", "error", "-i", "pipe:0", "-f", "rawvideo", "-pix_fmt", "yuv420p", "pipe:1"}, bytes);
    };
    const auto frame = decode(mp4);
    options[options.indexOf("-vf") + 1] = QStringLiteral("format=yuv420p");
    const auto baseline = decode(encode());
    if (frame.size() != width * height * 3 / 2 || baseline.size() != frame.size()) return false;
    const int expected[] = {16, 235, 63, 173, 32};
    for (int i = 0; i < 5; ++i)
        if (qAbs(int(uchar(frame.at(32 + i * 64))) - expected[i]) > 4) return false;
    const auto edgeSum = [&](const QByteArray& pixels) {
        int sum = 0;
        for (int y = 40; y < height; y += 16) {
            for (int i = y * width + 1; i < (y + 1) * width; ++i) {
                if (source.at(4 * i) != source.at(4 * (i - 1)))
                    sum += qAbs(uchar(pixels.at(i)) - uchar(pixels.at(i - 1)));
            }
        }
        return sum;
    };
    const int before = edgeSum(baseline);
    const int after = edgeSum(frame);
    QTextStream(stdout) << "Decoded edge contrast sum " << before << " -> " << after << Qt::endl;
    return after > before;
}
}  // namespace

int main(int argc, char** argv)
{
    using namespace miacode::video_export::detail;
    QCoreApplication app(argc, argv);
    if (!checkProfiles()) {
        QTextStream(stderr) << "Encoder profile mismatch" << Qt::endl;
        return 1;
    }
    const auto ffmpeg = resolveFfmpegExecutable();
    if (ffmpeg.isEmpty() || !hasEncoderToken(QString::fromUtf8(run(ffmpeg, {"-hide_banner", "-encoders"})), "libx264")) {
        QTextStream(stdout) << "MP4 sample skipped (no FFmpeg with libx264)" << Qt::endl;
        return 0;
    }
    if (!checkUnalignedPv(ffmpeg)) {
        QTextStream(stderr) << "300x300 PV conversion or lifetime check failed" << Qt::endl;
        return 1;
    }
    return checkMp4(ffmpeg) ? 0 : 1;
}
