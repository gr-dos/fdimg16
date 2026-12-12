/*
 * hostmain.c - FDIMG built for the host, for tests/mtools.sh: the
 * commands on image files, which need no drive, run on the host's own
 * files.  The drives are mockdisk.c's, empty; were a floppy drive
 * asked anything, it would show in the exit status (99).
 */

#include "fdimg.h"
#include "mockdisk.h"

int main(int argc, char **argv)
{
    int status;

    mock_reset();
    status = fdimg_main(argc, argv);
    return mock.bios_calls != 0 ? 99 : status;
}
