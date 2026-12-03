/*
 * file.h - the image file's calls on DOS, each of which can fail.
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

#endif
