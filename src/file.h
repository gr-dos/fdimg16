/*
 * file.h - the calls on DOS for the files FDIMG makes (images, and the
 * files and directories EXTRACT writes), each of which can fail.
 * src/file.c is the real one; tests/mockfile.c wraps it for the host
 * tests, to make each call fail when a test asks.
 */

#ifndef FILE_H
#define FILE_H

/* Creates a file that does not exist, for writing: never opens or
 * truncates one that does (errno is then EEXIST).  Returns a handle,
 * or -1. */
int file_create(const char *path);

/* Writes n bytes; returns how many were written, or -1. */
int file_write(int fd, const void *buf, unsigned n);

/* Returns 0, or -1. */
int file_close(int fd);

/* Renames a file to a name no file has: a file of that name is never
 * replaced (errno is then EEXIST).  Returns 0, or -1. */
int file_rename(const char *from, const char *to);

/* Returns 0, or -1. */
int file_remove(const char *path);

/* Whether a file or directory has this name. */
int file_exists(const char *path);

/* The length of a file, or -1 if it cannot be opened. */
long file_length(const char *path);

/* DOS's attributes of a file or directory (FILE_* below), or -1 if
 * there is none of that name.  The root of a drive has none to DOS. */
#define FILE_RDONLY 0x01
#define FILE_HIDDEN 0x02
#define FILE_SYSTEM 0x04
#define FILE_DIR    0x10
#define FILE_ARCH   0x20
int file_attr(const char *path);

/* Makes a directory.  Returns 0, or -1 (also when the name exists). */
int file_mkdir(const char *path);

/* Gives an open file DOS's packed date and time of last modification,
 * which it keeps when closed: the last call before file_close.
 * Returns 0, or -1. */
int file_set_time(int fd, unsigned date, unsigned time);

/* Sets a file's attributes (FILE_RDONLY, FILE_HIDDEN, FILE_SYSTEM,
 * FILE_ARCH).  Returns 0, or -1. */
int file_set_attr(const char *path, unsigned attr);

#endif
