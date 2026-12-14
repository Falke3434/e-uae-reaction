#include <exec/exec.h>
APTR AllocSysObjectTags(ULONG type, ...);
void FreeSysObject(ULONG type, APTR obj);
BYTE OpenDevice(CONST_STRPTR name, ULONG unit, struct IORequest *io, ULONG flags);
void CloseDevice(struct IORequest *io);
BYTE DoIO(struct IORequest *io);
