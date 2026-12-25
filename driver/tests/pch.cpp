#include "pch.h"

// Initialize the mock J2534 function pointers for driver
// These match the extern declarations in shim_loader.h (included via driver headers)

PTOPEN _PassThruOpen = MockPassThruOpen;
PTCLOSE _PassThruClose = MockPassThruClose;
PTCONNECT _PassThruConnect = MockPassThruConnect;
PTDISCONNECT _PassThruDisconnect = MockPassThruDisconnect;
PTREADMSGS _PassThruReadMsgs = MockPassThruReadMsgs;
PTWRITEMSGS _PassThruWriteMsgs = MockPassThruWriteMsgs;
PTSTARTMSGFILTER _PassThruStartMsgFilter = MockPassThruStartMsgFilter;
PTSTOPMSGFILTER _PassThruStopMsgFilter = MockPassThruStopMsgFilter;
PTIOCTL _PassThruIoctl = MockPassThruIoctl;
PTGETLASTERROR _PassThruGetLastError = MockPassThruGetLastError;