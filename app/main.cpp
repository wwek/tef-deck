#include "app.h"
#include "cli.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int argc, char** argv)
{
    if (argc >= 2 && argv[1] != nullptr && std::strcmp(argv[1], "--headless") == 0) {
        return tefconsole::app::runCli(argc, argv);
    }
    int width = 1380;
    int height = 860;
    if (const char* w = std::getenv("TEF_WIN_W")) {
        int v = std::atoi(w);
        if (v >= 640 && v <= 4096) width = v;
    }
    if (const char* h = std::getenv("TEF_WIN_H")) {
        int v = std::atoi(h);
        if (v >= 480 && v <= 2160) height = v;
    }
    tefconsole::app::DesktopApp app;
    if (!app.init("TEF668X Console", width, height)) {
        std::fprintf(stderr, "failed to initialize desktop app\n");
        return 1;
    }
    return app.run();
}
