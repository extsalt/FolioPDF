#include "ui/Icons.hpp"
#include "ui/MainWindow.hpp"

#include <QApplication>
#include <QStyleFactory>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName("FolioPDF");
    app.setOrganizationName("FolioPDF");
    app.setApplicationVersion("1.0.0");

    if (QStyleFactory::keys().contains("Fusion")) {
        app.setStyle("Fusion");
    }
    app.setWindowIcon(folio::ui::vectorIcon(folio::ui::IconId::BrandLogo, Qt::white, 64));

    folio::ui::MainWindow win;
    win.show();

    return app.exec();
}
