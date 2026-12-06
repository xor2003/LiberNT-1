/*
 * PROJECT:     LiberNT API tests
 * LICENSE:     GPL-3.0-or-later (https://spdx.org/licenses/GPL-3.0-or-later)
 * PURPOSE:     Tests asynchronous client calls with NDR 6.x stub descriptors
 * COPYRIGHT:   Copyright 2026 LiberNT contributors
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <rpc.h>
#include <rpcasync.h>
#include <ndrtypes.h>

#define ENDPOINT L"LiberNTAsyncClientCall"
#define INPUT_VALUE 0x51f00d1
#define WAIT_TIMEOUT_MS 5000

#define OI2_HAS_EXTENSIONS 0x40
#define OI2_HAS_ASYNC_HANDLE 0x80
#define EXT_HAS_NEW_CORR_DESC 0x01
#define PARAM_IN_BASETYPE 0x0048
#define PARAM_OUT_BASETYPE_SIMPLE_REF 0x2150

#define ASYNC_INTERFACE_ID {{0x6c7e2a91, 0x53d4, 0x4f68, {0x9b, 0x21, 0x7a, 0x4c, 0x5e, 0x60, 0x13, 0x82}}, {1, 0}}
#define NDR_SYNTAX {{0x8a885d04, 0x1ceb, 0x11c9, {0x9f, 0xe8, 0x08, 0x00, 0x2b, 0x10, 0x48, 0x60}}, {2, 0}}

static RPC_CLIENT_INTERFACE ClientInterface =
{
    sizeof(RPC_CLIENT_INTERFACE), ASYNC_INTERFACE_ID, NDR_SYNTAX, NULL, 0, NULL, 0, NULL, 0
};

static RPC_SERVER_INTERFACE ServerInterface =
{
    sizeof(RPC_SERVER_INTERFACE), ASYNC_INTERFACE_ID, NDR_SYNTAX, NULL, 0, NULL, NULL, NULL, 0
};

static RPC_DISPATCH_FUNCTION ServerFunctions[] = { NULL };
static RPC_DISPATCH_TABLE ServerDispatchTable = { ARRAYSIZE(ServerFunctions), ServerFunctions, 0 };

static UCHAR AsyncEchoFormat[64];
static UCHAR AsyncEchoTypeFormat[16];
static RPC_ASYNC_STATE AsyncStates[3];
static ULONG NextAsyncState;

static LONG ServerCalls;
static LONG ServerBufferLength;
static LONG ServerInput;
static LONG ServerStatus;

typedef struct _ASYNC_ECHO_RESULT
{
    ULONG CallException;
    DWORD WaitResult;
    RPC_STATUS CompleteStatus;
    ULONG Output;
    ULONG ServerInput;
    ULONG ServerBufferLength;
    RPC_STATUS ServerStatus;
} ASYNC_ECHO_RESULT;

static void * __RPC_USER AsyncTestAllocate(SIZE_T Size)
{
    return HeapAlloc(GetProcessHeap(), 0, Size);
}

static void __RPC_USER AsyncTestFree(void *Pointer)
{
    HeapFree(GetProcessHeap(), 0, Pointer);
}

static VOID Write16(UCHAR *Buffer, USHORT Value)
{
    Buffer[0] = (UCHAR)Value;
    Buffer[1] = (UCHAR)(Value >> 8);
}

static VOID Write32(UCHAR *Buffer, ULONG Value)
{
    Buffer[0] = (UCHAR)Value;
    Buffer[1] = (UCHAR)(Value >> 8);
    Buffer[2] = (UCHAR)(Value >> 16);
    Buffer[3] = (UCHAR)(Value >> 24);
}

static VOID BuildAsyncEchoFormat(VOID)
{
    UCHAR *Param;
    ULONG PointerSize = sizeof(PVOID);
    ULONG ExtensionSize = PointerSize == 8 ? 10 : 8;

    memset(AsyncEchoFormat, 0, sizeof(AsyncEchoFormat));
    AsyncEchoFormat[0] = 0;
    AsyncEchoFormat[1] = Oi_HAS_RPCFLAGS | Oi_USE_NEW_INIT_ROUTINES;
    Write32(AsyncEchoFormat + 2, 0);
    Write16(AsyncEchoFormat + 6, 0);
    Write16(AsyncEchoFormat + 8, (USHORT)(4 * PointerSize));
    AsyncEchoFormat[10] = FC_BIND_PRIMITIVE;
    AsyncEchoFormat[11] = 0;
    Write16(AsyncEchoFormat + 12, (USHORT)PointerSize);
    Write16(AsyncEchoFormat + 14, sizeof(ULONG));
    Write16(AsyncEchoFormat + 16, sizeof(ULONG));
    AsyncEchoFormat[18] = OI2_HAS_EXTENSIONS | OI2_HAS_ASYNC_HANDLE;
    AsyncEchoFormat[19] = 2;
    AsyncEchoFormat[20] = (UCHAR)ExtensionSize;
    AsyncEchoFormat[21] = EXT_HAS_NEW_CORR_DESC;

    Param = AsyncEchoFormat + 20 + ExtensionSize;
    Write16(Param + 0, PARAM_IN_BASETYPE);
    Write16(Param + 2, (USHORT)(2 * PointerSize));
    Param[4] = FC_LONG;
    Param[5] = 0;

    Param += 6;
    Write16(Param + 0, PARAM_OUT_BASETYPE_SIMPLE_REF);
    Write16(Param + 2, (USHORT)(3 * PointerSize));
    Param[4] = FC_LONG;
    Param[5] = 0;
}

static void __RPC_STUB ServerEcho(PRPC_MESSAGE Message)
{
    ULONG Input = 0;
    RPC_STATUS Status;

    InterlockedExchange(&ServerBufferLength, Message->BufferLength);
    if (Message->BufferLength == sizeof(Input) && Message->Buffer)
        memcpy(&Input, Message->Buffer, sizeof(Input));
    InterlockedExchange(&ServerInput, Input);

    Message->BufferLength = sizeof(Input);
    Status = I_RpcGetBuffer(Message);
    if (Status == RPC_S_OK)
    {
        Input++;
        memcpy(Message->Buffer, &Input, sizeof(Input));
    }
    InterlockedExchange(&ServerStatus, Status);
    InterlockedIncrement(&ServerCalls);
}

static VOID InitStubDesc(MIDL_STUB_DESC *StubDesc, ULONG Version)
{
    memset(StubDesc, 0, sizeof(*StubDesc));
    StubDesc->RpcInterfaceInformation = &ClientInterface;
    StubDesc->pfnAllocate = AsyncTestAllocate;
    StubDesc->pfnFree = AsyncTestFree;
    StubDesc->pFormatTypes = AsyncEchoTypeFormat;
    StubDesc->fCheckBounds = 1;
    StubDesc->Version = Version;
    StubDesc->MIDLVersion = 0x08010274;
}

static RPC_BINDING_HANDLE Bind(VOID)
{
    RPC_BINDING_HANDLE Binding = NULL;
    RPC_WSTR StringBinding;
    RPC_STATUS Status;

    Status = RpcStringBindingComposeW(NULL, (RPC_WSTR)L"ncalrpc", NULL, (RPC_WSTR)ENDPOINT, NULL, &StringBinding);
    ok_long(Status, RPC_S_OK);
    if (Status != RPC_S_OK)
        return NULL;
    Status = RpcBindingFromStringBindingW(StringBinding, &Binding);
    ok_long(Status, RPC_S_OK);
    RpcStringFreeW(&StringBinding);
    return Status == RPC_S_OK ? Binding : NULL;
}

static VOID InvokeAsyncEcho(RPC_BINDING_HANDLE Binding, ULONG Version, ULONG Input, ASYNC_ECHO_RESULT *Result)
{
    MIDL_STUB_DESC StubDesc;
    PRPC_ASYNC_STATE Async;
    HANDLE Event;
    LONG_PTR Reply = 0;
    RPC_STATUS Status;

    memset(Result, 0, sizeof(*Result));
    Result->WaitResult = WAIT_FAILED;
    Result->CompleteStatus = RPC_S_ASYNC_CALL_PENDING;
    Result->Output = 0xcccccccc;

    Event = CreateEventW(NULL, FALSE, FALSE, NULL);
    ok(Event != NULL, "CreateEvent failed: %lu\n", GetLastError());
    if (!Event)
        return;

    Async = &AsyncStates[NextAsyncState++ % ARRAYSIZE(AsyncStates)];
    Status = RpcAsyncInitializeHandle(Async, sizeof(*Async));
    ok_long(Status, RPC_S_OK);
    if (Status == RPC_S_OK)
    {
        Async->NotificationType = RpcNotificationTypeEvent;
        Async->u.hEvent = Event;
        InitStubDesc(&StubDesc, Version);

        RpcTryExcept
        {
            NdrAsyncClientCall(&StubDesc, AsyncEchoFormat, Async, Binding, Input, &Result->Output);
        }
        RpcExcept(EXCEPTION_EXECUTE_HANDLER)
        {
            Result->CallException = RpcExceptionCode();
        }
        RpcEndExcept

        if (!Result->CallException)
        {
            Result->WaitResult = WaitForSingleObject(Event, WAIT_TIMEOUT_MS);
            if (Result->WaitResult == WAIT_OBJECT_0)
                Result->CompleteStatus = RpcAsyncCompleteCall(Async, &Reply);
        }
    }

    CloseHandle(Event);
    Result->ServerInput = (ULONG)InterlockedCompareExchange(&ServerInput, 0, 0);
    Result->ServerBufferLength = (ULONG)InterlockedCompareExchange(&ServerBufferLength, 0, 0);
    Result->ServerStatus = (RPC_STATUS)InterlockedCompareExchange(&ServerStatus, 0, 0);
}

static VOID TestAcceptedVersion(RPC_BINDING_HANDLE Binding, ULONG Version, ULONG Input)
{
    ASYNC_ECHO_RESULT Result;

    InvokeAsyncEcho(Binding, Version, Input, &Result);
    ok(Result.CallException == 0, "NDR %#lx call raised %lu\n", Version, Result.CallException);
    if (Result.CallException)
        return;
    ok(Result.WaitResult == WAIT_OBJECT_0, "NDR %#lx wait returned %lu\n", Version, Result.WaitResult);
    ok(Result.CompleteStatus == RPC_S_OK, "NDR %#lx completion returned %lu\n", Version, Result.CompleteStatus);
    ok(Result.Output == Input + 1, "NDR %#lx output %#lx, expected %#lx\n", Version, Result.Output, Input + 1);
    ok(Result.ServerInput == Input, "NDR %#lx server input %#lx, expected %#lx\n", Version, Result.ServerInput, Input);
    ok(Result.ServerBufferLength == sizeof(Input), "NDR %#lx server input length %lu\n", Version, Result.ServerBufferLength);
    ok(Result.ServerStatus == RPC_S_OK, "NDR %#lx server buffer status %lu\n", Version, Result.ServerStatus);
}

static VOID TestNdr64AsyncServerCallAllExport(VOID)
{
    HMODULE Module;
    FARPROC EntryPoint;

    if (sizeof(PVOID) != 8)
    {
        skip("Ndr64AsyncServerCallAll is exported by 64-bit rpcrt4 only\n");
        return;
    }

    Module = GetModuleHandleW(L"rpcrt4.dll");
    ok(Module != NULL, "rpcrt4 is not loaded\n");
    if (!Module)
        return;
    EntryPoint = GetProcAddress(Module, "Ndr64AsyncServerCallAll");
    ok(EntryPoint != NULL, "rpcrt4 does not export Ndr64AsyncServerCallAll\n");
}

START_TEST(AsyncClientCall)
{
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;

    BuildAsyncEchoFormat();
    ServerFunctions[0] = ServerEcho;
    ServerInterface.DispatchTable = &ServerDispatchTable;

    Status = RpcServerUseProtseqEpW((RPC_WSTR)L"ncalrpc", RPC_C_PROTSEQ_MAX_REQS_DEFAULT, (RPC_WSTR)ENDPOINT, NULL);
    ok(Status == RPC_S_OK, "RpcServerUseProtseqEpW returned %ld\n", Status);
    Status = RpcServerRegisterIf(&ServerInterface, NULL, NULL);
    ok(Status == RPC_S_OK, "RpcServerRegisterIf returned %ld\n", Status);
    Status = RpcServerListen(1, RPC_C_LISTEN_MAX_CALLS_DEFAULT, TRUE);
    ok(Status == RPC_S_OK, "RpcServerListen returned %ld\n", Status);
    if (Status != RPC_S_OK)
        return;

    TestNdr64AsyncServerCallAllExport();

    Binding = Bind();
    if (Binding)
    {
        TestAcceptedVersion(Binding, 0x60001, INPUT_VALUE);
        TestAcceptedVersion(Binding, 0x60002, INPUT_VALUE + 1);
        RpcBindingFree(&Binding);
    }

    Status = RpcMgmtStopServerListening(NULL);
    ok(Status == RPC_S_OK, "RpcMgmtStopServerListening returned %ld\n", Status);
    Status = RpcMgmtWaitServerListen();
    ok(Status == RPC_S_OK, "RpcMgmtWaitServerListen returned %ld\n", Status);
    Status = RpcServerUnregisterIf(NULL, NULL, FALSE);
    ok(Status == RPC_S_OK, "RpcServerUnregisterIf returned %ld\n", Status);
}
