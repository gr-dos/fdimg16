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
    struct mock_fail mkdir, set_time, set_attr;
    struct mock_fail lost;      /* a write that says it wrote, and did
                                   not */
    int short_write;            /* a failing write writes half, as a
                                   full disk does, and does not return -1 */
    unsigned long creates, renames, removes;    /* calls that were made */
    unsigned long writes, mkdirs;
    /* Called before the write after this many (0 for never). */
    unsigned long write_hook_after;
    void (*write_hook)(void);
    /* file_set_attr's calls: how many, and the last one's */
    unsigned long attr_sets;
    unsigned last_attr;
    char last_attr_path[256];
};

extern struct mockfile mockfile;

void mockfile_reset(void);

#endif
