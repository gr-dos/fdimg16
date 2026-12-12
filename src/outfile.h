/*
 * outfile.h - making a file under a temporary name, and giving it its
 * own only when it is whole
 *
 * A file is written to a temporary file in the directory it is to be
 * in (~FDInnn.$$$), and only when that is whole, closed and of the
 * right length is it given its name.  A file that is already there
 * (--overwrite) is not touched until then: it is renamed aside to
 * another ~FDInnn.$$$, the new one is renamed into place, and the old
 * one is deleted last.  If a step fails the ones before it are undone,
 * and a file that cannot be removed or renamed back stays under its
 * ~FDInnn.$$$ name, which the user is told.  The temporary file is
 * created as a new file, so one kept from an earlier failure is never
 * written over.  (GR-Tree and GR-DOS's MOVE replace a file the same
 * way.)  READ's images and EXTRACT's files are both made so.
 */

#ifndef OUTFILE_H
#define OUTFILE_H

#define SCRATCH_NAMES 1000
#define PATH_BYTES 144          /* a command line's 127, and a name */

/* Whether a file of this path has room for its temporary name. */
int outfile_fits(const char *path);

/* Creates the temporary file for `path`, its name in temp
 * (PATH_BYTES).  Returns its handle, or -1 with errno set: EEXIST if
 * every temporary name is taken. */
int outfile_create(const char *path, char *temp);

/* Removes a temporary file this command made, saying so if it cannot. */
void outfile_discard(const char *temp);

/* Gives the finished temporary file temp the name path, replacing a
 * file of that name only if overwrite is set.  `what` is what the file
 * is ("image", "file"), for the messages.  Returns 1, or 0 after
 * reporting why not; the file that was there, if any, is then as it
 * was, or the user has been told what it is called now. */
int outfile_publish(const char *path, const char *temp, int overwrite,
                    const char *what);

#endif
