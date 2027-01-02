#ifndef UAE_CAPSIMAGE_STATIC_H
#define UAE_CAPSIMAGE_STATIC_H

typedef unsigned char UBYTE;
typedef UBYTE *PUBYTE;
typedef unsigned int UDWORD;
typedef int SDWORD;
typedef UDWORD *PUDWORD;
typedef void *PVOID;

typedef int CapsLong;
typedef unsigned int CapsULong;
typedef UBYTE CapsUByte;

#define DF_2  (1UL << 2)
#define DF_4  (1UL << 4)
#define DF_5  (1UL << 5)
#define DF_8  (1UL << 8)
#define DF_9  (1UL << 9)
#define DF_11 (1UL << 11)
#define DF_12 (1UL << 12)
#define DF_14 (1UL << 14)
#define DF_31 (1UL << 31)

#include <caps/CapsAPI.h>

CapsLong CAPSInit (void);
CapsLong CAPSExit (void);
CapsLong CAPSAddImage (void);
CapsLong CAPSRemImage (CapsLong id);
CapsLong CAPSLockImageMemory (CapsLong id, CapsUByte *buffer,
                              CapsULong length, CapsULong flag);
CapsLong CAPSUnlockImage (CapsLong id);
CapsLong CAPSLoadImage (CapsLong id, CapsULong flag);
CapsLong CAPSGetImageInfo (struct CapsImageInfo *info, CapsLong id);
CapsLong CAPSLockTrack (void *info, CapsLong id, CapsULong cylinder,
                        CapsULong head, CapsULong flag);
CapsLong CAPSUnlockTrack (CapsLong id, CapsULong cylinder, CapsULong head);
CapsLong CAPSUnlockAllTracks (CapsLong id);
CapsLong CAPSGetVersionInfo (void *info, CapsULong flag);

#endif
