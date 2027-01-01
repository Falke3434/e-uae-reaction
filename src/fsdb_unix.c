 /*
  * UAE - The Un*x Amiga Emulator
  *
  * Library of functions to make emulated filesystem as independent as
  * possible of the host filesystem's capabilities.
  * This is the Unix version.
  *
  * Copyright 1999 Bernd Schmidt
  */

#include "sysconfig.h"
#include "sysdeps.h"

#include "fsdb.h"
#include "filesys_cdfs.h"   /* v16: built-in CD file system */

#ifdef TARGET_AMIGAOS
#include <dos/dosextens.h>
#include <proto/dos.h>
#endif

#define TRACING_ENABLED 0
#if TRACING_ENABLED
#define TRACE(x)	do { write_log x; } while(0)
#else
#define TRACE(x)
#endif

int dos_errno (void)
{
    int e = errno;

    switch (e) {
	case ENOMEM:	return ERROR_NO_FREE_STORE;
	case EEXIST:	return ERROR_OBJECT_EXISTS;
	case EACCES:	return ERROR_WRITE_PROTECTED;
	case ENOENT:	return ERROR_OBJECT_NOT_AROUND;
	case ENOTDIR:	return ERROR_OBJECT_WRONG_TYPE;
	case ENOSPC:	return ERROR_DISK_IS_FULL;
	case EBUSY:       	return ERROR_OBJECT_IN_USE;
	case EISDIR:	return ERROR_OBJECT_WRONG_TYPE;
#if defined(ETXTBSY)
	case ETXTBSY:	return ERROR_OBJECT_IN_USE;
#endif
#if defined(EROFS)
	case EROFS:       	return ERROR_DISK_WRITE_PROTECTED;
#endif
#if defined(ENOTEMPTY)
#if ENOTEMPTY != EEXIST
	case ENOTEMPTY:	return ERROR_DIRECTORY_NOT_EMPTY;
#endif
#endif
	default:
	TRACE (("FSDB: Unimplemented error: %s\n", strerror (e)));
	return ERROR_NOT_IMPLEMENTED;
    }
}

/* Return nonzero for any name we can't create on the native filesystem.  */
int fsdb_name_invalid (const char *n)
{
    if (strcmp (n, FSDB_FILE) == 0)
	return 1;
    if (n[0] != '.')
	return 0;
    if (n[1] == '\0')
	return 1;
    return n[1] == '.' && n[2] == '\0';
}

int fsdb_exists (char *nname)
{
    struct stat statbuf;

    return (stat (nname, &statbuf) != -1);
}

/* For an a_inode we have newly created based on a filename we found on the
 * native fs, fill in information about this file/directory.  */
int fsdb_fill_file_attrs (a_inode *base, a_inode *aino)
{
    struct stat statbuf;
    /* This really shouldn't happen...  */
    if (stat (aino->nname, &statbuf) == -1)
	return 0;
    aino->dir = S_ISDIR (statbuf.st_mode) ? 1 : 0;
#ifdef TARGET_AMIGAOS
    {
	BPTR lock;
	struct FileInfoBlock fib __attribute__((aligned(4)));
	int mode;
	char *comment;

	lock = Lock (aino->nname, SHARED_LOCK);
	if (!lock)
	    return 0;
#ifdef __amigaos4__
	{
	    struct ExamineData *exd;

	    exd = ExamineObjectTags (EX_LockInput, lock, TAG_END);
	    UnLock (lock);
	    if (!exd)
		return 0;
	    mode = exd->Protection & 0xff;
	    comment = exd->Comment && exd->Comment[0]
		? my_strdup (exd->Comment) : 0;
	    FreeDosObject (DOS_EXAMINEDATA, exd);
	}
#else
	if (!Examine (lock, &fib)) {
	    UnLock (lock);
	    return 0;
	}
	UnLock (lock);
	mode = fib.fib_Protection & 0xff;
	comment = fib.fib_Comment[0] ? my_strdup (fib.fib_Comment) : 0;
#endif
	if (aino->comment)
	    xfree (aino->comment);
	aino->amigaos_mode = mode;
	aino->comment = comment;
	return 1;
    }
#else
    aino->amigaos_mode = ((S_IXUSR & statbuf.st_mode ? 0 : A_FIBF_EXECUTE)
			  | (S_IWUSR & statbuf.st_mode ? 0 : A_FIBF_WRITE)
			  | (S_IRUSR & statbuf.st_mode ? 0 : A_FIBF_READ));
    return 1;
#endif
}

int fsdb_set_file_attrs (a_inode *aino)
{
#ifdef TARGET_AMIGAOS
    LONG mask = aino->amigaos_mode & 0xff;

    if (aino->comment && strlen (aino->comment) >= 80)
	return ERROR_BAD_NUMBER;
    if (!SetProtection (aino->nname, mask))
	return IoErr() ? IoErr() : ERROR_NOT_IMPLEMENTED;
    if (!SetComment (aino->nname, aino->comment ? aino->comment : ""))
	return IoErr() ? IoErr() : ERROR_NOT_IMPLEMENTED;

    aino->amigaos_mode = mask;
    aino->dirty = 1;
    return 0;
#else
    struct stat statbuf;
    int mask = aino->amigaos_mode;
    int mode;

    if (stat (aino->nname, &statbuf) == -1)
	return ERROR_OBJECT_NOT_AROUND;

    mode = statbuf.st_mode;
    /* Unix dirs behave differently than AmigaOS ones.  */
    if (! aino->dir) {
	if (mask & A_FIBF_READ)
	    mode &= ~S_IRUSR;
	else
	    mode |= S_IRUSR;

	if (mask & A_FIBF_WRITE)
	    mode &= ~S_IWUSR;
	else
	    mode |= S_IWUSR;

	if (mask & A_FIBF_EXECUTE)
	    mode &= ~S_IXUSR;
	else
	    mode |= S_IXUSR;

	chmod (aino->nname, mode);
    }

    aino->amigaos_mode = mask;
    aino->dirty = 1;
    return 0;
#endif
}

/* Return nonzero if we can represent the amigaos_mode of AINO within the
 * native FS.  Return zero if that is not possible.  */
int fsdb_mode_representable_p (const a_inode *aino)
{
#ifdef TARGET_AMIGAOS
    (void)aino;
    return 1;
#else
    if (aino->dir)
	return aino->amigaos_mode == 0;
    return (aino->amigaos_mode & (A_FIBF_DELETE | A_FIBF_SCRIPT | A_FIBF_PURE)) == 0;
#endif
}

int fsdb_comment_representable_p (const a_inode *aino)
{
#ifdef TARGET_AMIGAOS
    return !aino->comment || strlen (aino->comment) < 80;
#else
    (void)aino;
    return 0;
#endif
}

char *fsdb_create_unique_nname (a_inode *base, const char *suggestion)
{
    char tmp[256] = "__uae___";
    strncat (tmp, suggestion, 240);
    for (;;) {
	int i;
	char *p = build_nname (base->nname, tmp);
	if (access (p, R_OK) < 0 && errno == ENOENT) {
	    printf ("unique name: %s\n", p);
	    return p;
	}
	free (p);

	/* tmpnam isn't reentrant and I don't really want to hack configure
	 * right now to see whether tmpnam_r is available...  */
	for (i = 0; i < 8; i++) {
	    tmp[i] = "_abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"[rand () % 63];
	}
    }
}
