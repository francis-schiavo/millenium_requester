#include <QApplication>
#include <QColor>
#include <QPalette>
#include <QStyle>
#include <gtest/gtest.h>
#include <mr/ui/skin.h>

using mr::ui::applyWin2000Skin;

TEST(Skin, AppliesClassicPalette) {
    applyWin2000Skin(*qApp);
    EXPECT_EQ(qApp->palette().color(QPalette::Button), QColor("#d4d0c8"));
    EXPECT_EQ(qApp->palette().color(QPalette::Window), QColor("#d4d0c8"));
    EXPECT_EQ(qApp->palette().color(QPalette::Highlight), QColor("#0a246a"));
    EXPECT_EQ(qApp->palette().color(QPalette::HighlightedText), QColor("#ffffff"));
    EXPECT_EQ(qApp->style()->name().toLower(), "windows");
}
