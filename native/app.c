#include "prism.h"
#include <stdlib.h>
int main(int argc, char **argv)
{
    if (argc < 2) return tui_run(NULL);
    return cli_main(argc, argv);
}
