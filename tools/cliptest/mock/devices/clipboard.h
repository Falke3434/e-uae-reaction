#include <exec/exec.h>
#define CBD_POST (CMD_NONSTD+0)
#define CBD_CURRENTREADID (CMD_NONSTD+1)
#define CBD_CURRENTWRITEID (CMD_NONSTD+2)
#define CBD_CHANGEHOOK (CMD_NONSTD+3)
#define PRIMARY_CLIP 0
struct IOClipReq { struct Message io_Message; struct Device *io_Device; struct Unit *io_Unit; UWORD io_Command; UBYTE io_Flags; BYTE io_Error; ULONG io_Actual; ULONG io_Length; char *io_Data; ULONG io_Offset; LONG io_ClipID; };
