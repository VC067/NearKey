#include "pipe_server.h"
#include "../common/handles.h"

#include <sddl.h>

namespace nearkey {
namespace {
bool AwaitIo(HANDLE pipe, OVERLAPPED& io, HANDLE stop, DWORD timeout, DWORD& size) noexcept {
    HANDLE events[]{stop, io.hEvent};
    if (WaitForMultipleObjects(_countof(events), events, FALSE, timeout) == WAIT_OBJECT_0 + 1)
        return GetOverlappedResult(pipe, &io, &size, FALSE);
    CancelIoEx(pipe, &io);
    GetOverlappedResult(pipe, &io, &size, TRUE);
    return false;
}

bool ReadMessage(HANDLE pipe, HANDLE stop, HANDLE event, void* buffer, DWORD capacity,
                 DWORD& size, DWORD timeout) noexcept {
    OVERLAPPED io{};
    io.hEvent = event;
    ResetEvent(event);
    if (ReadFile(pipe, buffer, capacity, &size, &io)) return true;
    return GetLastError() == ERROR_IO_PENDING && AwaitIo(pipe, io, stop, timeout, size);
}

bool AllowedCaller(HANDLE pipe, bool settings) noexcept {
    if (!ImpersonateNamedPipeClient(pipe)) return false;
    HANDLE raw = nullptr;
    const bool opened = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &raw);
    if (!RevertToSelf()) TerminateProcess(GetCurrentProcess(), ERROR_CANNOT_IMPERSONATE);
    const auto token = TakeHandle(raw);
    if (!opened) return false;
    if (!settings) return IsSystemToken(token.get());

    BYTE admins[SECURITY_MAX_SID_SIZE]{};
    DWORD size = sizeof(admins);
    BOOL member = FALSE;
    return CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &size) &&
        CheckTokenMembership(token.get(), admins, &member) && member;
}
}

void ServePipe(const wchar_t* path, bool settings, HANDLE stop, PipeHandler handler,
               void* context) noexcept {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    // The client rights exclude FILE_CREATE_PIPE_INSTANCE (FILE_APPEND_DATA).
    const auto* acl = settings ? L"D:P(A;;GA;;;SY)(A;;0x00100103;;;BA)" : L"D:P(A;;GA;;;SY)";
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl, SDDL_REVISION_1,
                                                               &descriptor, nullptr)) return;
    SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
    auto pipe = TakeHandle(CreateNamedPipeW(path,
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        1, sizeof(Response), sizeof(Request), 200, &attributes));
    LocalFree(descriptor);
    auto event = TakeHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!pipe || !event) return;

    while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT) {
        OVERLAPPED connect{};
        connect.hEvent = event.get();
        ResetEvent(event.get());
        DWORD size = 0;
        if (!ConnectNamedPipe(pipe.get(), &connect)) {
            const auto error = GetLastError();
            if (error != ERROR_PIPE_CONNECTED &&
                !(error == ERROR_IO_PENDING && AwaitIo(pipe.get(), connect, stop, INFINITE, size)))
                break;
        }

        Request request{};
        Response response{};
        WipeOnExit erase_request(request);
        WipeOnExit erase_response(response);
        size = 0;
        if (ReadMessage(pipe.get(), stop, event.get(), &request, sizeof(request), size, 400) &&
            size == sizeof(request) && request.version == kProtocolVersion &&
            AllowedCaller(pipe.get(), settings)) {
            handler(request, response, settings, context);
            OVERLAPPED write{};
            write.hEvent = event.get();
            ResetEvent(event.get());
            if (WriteFile(pipe.get(), &response, sizeof(response), &size, &write) ||
                (GetLastError() == ERROR_IO_PENDING &&
                    AwaitIo(pipe.get(), write, stop, 400, size))) {
                // Keep the server instance connected until TransactNamedPipe reads its
                // response and closes the handle. An unresponsive caller is bounded.
                BYTE unused{};
                ReadMessage(pipe.get(), stop, event.get(), &unused, 1, size, 150);
            }
        }
        DisconnectNamedPipe(pipe.get());
    }
}
}
