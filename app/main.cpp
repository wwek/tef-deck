#include "app.h"
#include "cli.h"

#include <cstdio>
#include <cstring>

int main(int argc, char** argv)
{
    if (argc >= 2 && argv[1] != nullptr && std::strcmp(argv[1], "--headless") == 0) {
        return tefconsole::app::runCli(argc, argv);
    }
    tefconsole::app::DesktopApp app;
    if (!app.init("TEF668X Console", 1280, 840)) {
        std::fprintf(stderr, "failed to initialize desktop app\n");
        return 1;
    }
    return app.run();
}
