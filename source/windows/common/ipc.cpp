#include "ipc.h"
#include "handles.h"

namespace nearkey {
namespace {
bool IsNearKeyService(HANDLE pipe) noexcept {
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe, &pid)) return false;
    SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!manager) return false;
    SC_HANDLE service = OpenServiceW(manager, kServiceName, SERVICE_QUERY_STATUS);
    SERVICE_STATUS_PROCESS status{};
    DWORD size = 0;
    const bool valid = service && QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
        reinterpret_cast<BYTE*>(&status), sizeof(status), &size) &&
        status.dwCurrentState == SERVICE_RUNNING && status.dwProcessId == pid;
    if (service) CloseServiceHandle(service);
    CloseServiceHandle(manager);
    return valid;
}
}

bool CallPipe(const wchar_t* path, const Request& request, Response& response,
              DWORD timeout_ms) noexcept {
    response = {};
    auto pipe = TakeHandle(CreateFileW(path, FILE_READ_DATA | FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
        0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
    if (!pipe || !IsNearKeyService(pipe.get())) return false;
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr)) return false;

    auto event = TakeHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) return false;
    const auto deadline = GetTickCount64() + timeout_ms;
    auto finish = [&](OVERLAPPED& operation, DWORD& size) noexcept {
        const auto now = GetTickCount64();
        const auto wait_ms = now < deadline ? static_cast<DWORD>(deadline - now) : 0;
        if (WaitForSingleObject(event.get(), wait_ms) == WAIT_OBJECT_0)
            return GetOverlappedResult(pipe.get(), &operation, &size, FALSE) != FALSE;
        CancelIoEx(pipe.get(), &operation);
        GetOverlappedResult(pipe.get(), &operation, &size, TRUE);
        return false;
    };

    OVERLAPPED write{};
    write.hEvent = event.get();
    DWORD size = 0;
    if (!WriteFile(pipe.get(), &request, sizeof(request), &size, &write) &&
        (GetLastError() != ERROR_IO_PENDING || !finish(write, size))) return false;
    if (size != sizeof(request)) return false;

    OVERLAPPED read{};
    read.hEvent = event.get();
    ResetEvent(event.get());
    const bool received = ReadFile(pipe.get(), &response, sizeof(response), &size, &read) ||
        (GetLastError() == ERROR_IO_PENDING && finish(read, size));
    if (received && size == sizeof(response) && response.version == kProtocolVersion) return true;
    SecureZeroMemory(&response, sizeof(response));
    return false;
}
}
