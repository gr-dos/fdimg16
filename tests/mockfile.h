/*
 * mockfile.h - src/file.c with failures to order, for the host tests
 */

#ifndef MOCKFILE_H
#define MOCKFILE_H

/* A call to fail: the nth from now (1 for the next; 0 for none), and
 * how many calls in a row from that one. */
struct mock_fail {
    unsigned nth, count;
};

struct mockfile {
    struct mock_fail create, write, close, rename, remove;
    struct mock_fail lost;      /* a write that says it wrote, and did
                                   not */
    int short_write;            /* a failing write writes half, as a
                                   full disk does, and does not return -1 */
    unsigned long creates, renames, removes;    /* calls that were made */
};

extern struct mockfile mockfile;

void mockfile_reset(void);

#endif
