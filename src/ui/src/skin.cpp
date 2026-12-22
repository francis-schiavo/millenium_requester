#include <QApplication>
#include <QColor>
#include <QFont>
#include <QPalette>
#include <QStringList>
#include <QStyleFactory>
#include <mr/ui/skin.h>

namespace mr::ui {

void applyWin2000Skin(QApplication& app) {
    if (QStyle* style = QStyleFactory::create("Windows")) {
        app.setStyle(style);
    }

    const QColor face("#d4d0c8");
    const QColor white("#ffffff");
    const QColor black("#000000");

    QPalette palette;
    palette.setColor(QPalette::Window, face);
    palette.setColor(QPalette::Button, face);
    palette.setColor(QPalette::Base, white);
    palette.setColor(QPalette::AlternateBase, face);
    palette.setColor(QPalette::Highlight, QColor("#0a246a"));
    palette.setColor(QPalette::HighlightedText, white);
    palette.setColor(QPalette::Text, black);
    palette.setColor(QPalette::WindowText, black);
    palette.setColor(QPalette::ButtonText, black);
    palette.setColor(QPalette::Mid, QColor("#808080"));
    palette.setColor(QPalette::Dark, QColor("#404040"));
    palette.setColor(QPalette::Light, white);
    app.setPalette(palette);

    QFont font;
    font.setFamilies({"Tahoma", "Verdana", "DejaVu Sans"});
    font.setPointSize(9);
    app.setFont(font);
}

} // namespace mr::ui
