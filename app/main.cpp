#include "app.h"

#include <cstdio>
#include <cstring>

int main(int argc, char** argv)
{
    (void)argc;
    (void)argv;
    tefconsole::app::DesktopApp app;
    if (!app.init("TEF668X Console", 1280, 840)) {
        std::fprintf(stderr, "failed to initialize desktop app\n");
        return 1;
    }
    return app.run();
}
