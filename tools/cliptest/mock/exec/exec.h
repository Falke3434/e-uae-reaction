#ifndef MOCK_EXEC_H
#define MOCK_EXEC_H
typedef unsigned int ULONG; typedef int LONG; typedef unsigned short UWORD; typedef short WORD;
typedef unsigned char UBYTE; typedef signed char BYTE; typedef void *APTR; typedef const char *CONST_STRPTR; typedef ULONG Tag;
struct Node { struct Node *ln_Succ,*ln_Pred; UBYTE ln_Type; BYTE ln_Pri; char *ln_Name; };
struct MsgPort; struct Device; struct Unit;
struct Message { struct Node mn_Node; struct MsgPort *mn_ReplyPort; UWORD mn_Length; };
struct IORequest { struct Message io_Message; struct Device *io_Device; struct Unit *io_Unit; UWORD io_Command; UBYTE io_Flags; BYTE io_Error; };
#define CMD_READ 2
#define CMD_WRITE 3
#define CMD_UPDATE 4
#define CMD_NONSTD 9
#define TAG_END 0
enum { ASOT_IOREQUEST = 0, ASOT_PORT = 2 };
#define ASOIOR_Size 0x80000001
#define ASOIOR_ReplyPort 0x80000003
#endif
