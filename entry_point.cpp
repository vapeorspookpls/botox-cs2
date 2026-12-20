#include "core/menu/menu_deps.h"
#include "core/lua/lua.h"

#include "core/utils/utils.h"
#include "core/schema/schema.h"
#include "core/hooks/hooks.h"
#include "valve/interfaces/interfaces.h"

#include "valve/functions/functions.h"

#include <shellapi.h>



unsigned long EntryPoint(HMODULE hModule)
{
    Utils::Console::Attach();
    Utils::SDL3::Setup();
    Interfaces::Setup();
    Functions::Setup();

    SchemaManager::Setup();
    HooksManager::Setup();

    while (!g_ctx.m_eject_requested)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

    MESSAGE_INFO("[eject] start");
    g_ctx.m_unloading = true;
    g_lua.shutdown();
    MESSAGE_INFO("[eject] lua shutdown done");
    HooksManager::Destroy();
    std::this_thread::sleep_for(std::chrono::milliseconds(200)); // let in-flight detours return before unmapping
    MESSAGE_INFO("[eject] last line before FreeLibrary ( crash after this = game touching something we left )");
    Utils::Console::Destroy();

    FreeLibraryAndExitThread(hModule, 0);
}

BOOL WINAPI DllMain(HINSTANCE hinstDLL, DWORD fdwReason, LPVOID lpvReserved)
{
    if (fdwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hinstDLL);
        if (HANDLE hThread = CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)EntryPoint, hinstDLL, 0, nullptr))
            CloseHandle(hThread);
    }
    // game exit without eject: Windows already killed our threads, the CRT would now destroy joinable std::threads = abort()
    if (fdwReason == DLL_PROCESS_DETACH && lpvReserved)
        TerminateProcess(GetCurrentProcess(), 0);
    return TRUE;
}
