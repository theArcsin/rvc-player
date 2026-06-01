#include "mainwindow.h"

#include <QApplication>
#include <QColor>
#include <QFont>
#include <QFontDatabase>
#include <QPalette>
#include <QStyleFactory>
#if defined(USE_LOCAL_RVC)
#include <onnxruntime_cxx_api.h>
#endif

namespace {

void applyBundledSourceSansDefault(QApplication &app)
{
    const int fontId = QFontDatabase::addApplicationFont(QStringLiteral(":/fonts/SourceSans3-Regular.ttf"));
    if (fontId < 0) {
        qDebug() << "Failed to load font";
        return;
    }
    const QStringList families = QFontDatabase::applicationFontFamilies(fontId);
    if (families.isEmpty()) {
        return;
    }
    QFont f(families.constFirst());
    const qreal pt = app.font().pointSizeF();
    if (pt > 0.0) {
        f.setPointSizeF(pt);
    } else if (app.font().pixelSize() > 0) {
        f.setPixelSize(app.font().pixelSize());
    } else {
        f.setPointSize(10);
    }
    app.setFont(f);
}

}

int main(int argc, char *argv[])
{
#if defined(USE_LOCAL_RVC)
    Ort::InitApi();
#endif
    QApplication a(argc, argv);

    applyBundledSourceSansDefault(a);

    a.setStyle(QStyleFactory::create("Fusion"));
    QPalette darkPalette;
    const QColor darkColor(45, 45, 45);
    const QColor disabledColor(127, 127, 127);

    darkPalette.setColor(QPalette::Window, darkColor);
    darkPalette.setColor(QPalette::WindowText, Qt::white);
    darkPalette.setColor(QPalette::Base, QColor(18, 18, 18));
    darkPalette.setColor(QPalette::AlternateBase, darkColor);
    darkPalette.setColor(QPalette::ToolTipBase, Qt::white);
    darkPalette.setColor(QPalette::ToolTipText, Qt::white);
    darkPalette.setColor(QPalette::Text, Qt::white);
    darkPalette.setColor(QPalette::Disabled, QPalette::Text, disabledColor);
    darkPalette.setColor(QPalette::Button, darkColor);
    darkPalette.setColor(QPalette::ButtonText, Qt::white);
    darkPalette.setColor(QPalette::Disabled, QPalette::ButtonText, disabledColor);
    darkPalette.setColor(QPalette::BrightText, Qt::red);
    darkPalette.setColor(QPalette::Link, QColor(52, 103, 146));
    darkPalette.setColor(QPalette::Highlight, QColor(52, 103, 146));
    darkPalette.setColor(QPalette::HighlightedText, Qt::black);
    darkPalette.setColor(QPalette::Disabled, QPalette::HighlightedText, disabledColor);
    a.setPalette(darkPalette);

    MainWindow w;
    w.show();
    return a.exec();
}
