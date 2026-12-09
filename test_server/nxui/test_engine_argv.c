/* Exercise the actual fork/exec path with a harmless engine fixture. */
#define main nxui_application_main
#include "nxui.c"
#undef main
int main(int argc, char **argv) {
    int code;
    if (argc != 3) return 2;
    root = argv[1]; engine = argv[2]; live = 1;
    display = XOpenDisplay(NULL);
    if (!display) return 3;
    if (!run_engine4("blend", "Look With Spaces.bin", "50", "look & echo MARKER", "25", 0)) return 4;
    waitpid(child, &code, 0);
    read_output();
    fputs(output, stdout);
    XCloseDisplay(display);
    return WIFEXITED(code) ? WEXITSTATUS(code) : 5;
}
