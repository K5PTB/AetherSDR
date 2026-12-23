// FT8/FT4 tool: decode parity, the window's receive path against WSJT-X's jt9 run directly (E2E-TEST-PLAN 1.1).
// Replays every slot .wav of a folder through Ft8ReceiveModel (the window's real path: shared memory, the decode
// passes, the replay rules) and writes each decode as TSV: file, utc, snr, dt, hz, message. No radio, no audio
// device, no network. Usage: ft8_parity_tool <wav folder> <jt9 path> <out.tsv> [--ap] [--depth N]
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8ReplayFile.h"
#include "models/RadioModel.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <cstdio>

using namespace AetherSDR;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList a = app.arguments();
    if (a.size() < 4) {
        std::fprintf(stderr, "usage: %s <wav folder> <jt9> <out.tsv> [--ap] [--depth N]\n", argv[0]);
        return 2;
    }
    const QString folder = a[1], jt9 = a[2], out = a[3];
    const bool ap = a.contains(QStringLiteral("--ap"));
    int depth = 3;
    if (const int i = int(a.indexOf(QStringLiteral("--depth"))); i > 0 && i + 1 < a.size()) depth = a[i + 1].toInt();

    QTemporaryDir dir;
    RadioModel radio;
    Ft8ReceiveModel model(radio);
    Ft8ToolConfig cfg;
    cfg.station.myCall = QStringLiteral("K5PTB");
    cfg.station.myGrid = QStringLiteral("EM10");
    cfg.decoder.jt9Path = jt9;
    cfg.decoder.depth = depth;
    cfg.decoder.enableAp = ap;
    cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
    cfg.saving.saveDir = dir.filePath(QStringLiteral("wav"));
    cfg.saving.wav = Ft8ToolConfig::Saving::Wav::None;
    model.setConfig(cfg);

    QFile f(out);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 3;
    QTextStream ts(&f);
    ts << "utc\tsnr\tdt\thz\tmessage\n";
    int count = 0;
    QObject::connect(&model, &Ft8ReceiveModel::decoded, [&](const Ft8Decode& d) {
        ts << QStringLiteral("%1").arg(d.slotUtc, 6, 10, QLatin1Char('0')) << '\t' << d.snr << '\t'
           << QString::number(d.dt, 'f', 1) << '\t' << d.hz << '\t' << d.message << '\n';
        ++count;
    });
    bool finished = false;
    QObject::connect(&model, &Ft8ReceiveModel::replayFinished, [&](int, int, const QString&) { finished = true; });

    QString why;
    if (!model.start()) {
        std::fprintf(stderr, "the model did not start (jt9 or shared memory)\n");
        return 4;
    }
    const QStringList files = Ft8Replay::filesFor(folder, true, &why);
    if (files.isEmpty() || !model.startReplay(files, &why)) {
        std::fprintf(stderr, "replay refused: %s\n", qPrintable(why));
        return 5;
    }
    QElapsedTimer t;
    t.start();
    while (!finished && t.elapsed() < 600000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        QThread::msleep(5);
    }
    model.stop();
    ts.flush();
    std::printf("%d files, %d decodes, %s\n", int(files.size()), count, finished ? "finished" : "TIMED OUT");
    return finished ? 0 : 6;
}
