#pragma once

#include "../common/ipc.h"

namespace nearkey {
using PipeHandler = void (*)(const Request&, Response&, bool, void*) noexcept;
void ServePipe(const wchar_t* path, bool settings, HANDLE stop, PipeHandler handler,
               void* context) noexcept;
}
