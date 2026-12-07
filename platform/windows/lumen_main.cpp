#include <windows.h>
#include <core/application/application.h>
#include <core/application/launch_args.h>
#include <game/application/game_application.h>
#include <cstdio>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

static LONG WINAPI _tmp_crash(EXCEPTION_POINTERS* e)
{
    FILE* f = nullptr;
    fopen_s(&f, "C:/Users/marco/AppData/Local/Temp/claude/s/871829416347/scratchpad/stack.txt", "w");
    if (!f) return EXCEPTION_CONTINUE_SEARCH;
    HANDLE proc = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME);
    SymInitialize(proc, nullptr, TRUE);
    CONTEXT ctx = *e->ContextRecord;
    fprintf(f, "code %08lX addr %p\n", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    if (ctx.Rip == 0) { ctx.Rip = *(DWORD64*)ctx.Rsp; ctx.Rsp += 8; }
    STACKFRAME64 sf{};
    sf.AddrPC.Offset = ctx.Rip; sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rbp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 40 && StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, thread, &sf, &ctx, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr); i++) {
        char buf[sizeof(SYMBOL_INFO) + 512] = {};
        SYMBOL_INFO* sym = (SYMBOL_INFO*)buf;
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 511;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{}; line.SizeOfStruct = sizeof(line); DWORD ld = 0;
        const bool has_sym = SymFromAddr(proc, sf.AddrPC.Offset, &disp, sym);
        const bool has_line = SymGetLineFromAddr64(proc, sf.AddrPC.Offset, &ld, &line);
        fprintf(f, "%2d %s  %s:%lu\n", i, has_sym ? sym->Name : "?", has_line ? line.FileName : "?", has_line ? line.LineNumber : 0);
    }
    fclose(f);
    return EXCEPTION_CONTINUE_SEARCH;
}

#if defined(LUMEN_EDITOR)
    #include <editor/application/editor_application.h>
#elif !defined(LUMEN_GAME)
    #error "lumen_main.cpp requires LUMEN_EDITOR or LUMEN_GAME"
#endif

#if !defined(LUMEN_CONSOLE)
static void _attach_console_or_null()
{
    FILE* dummy;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen_s(&dummy, "CONOUT$", "w", stdout);
        freopen_s(&dummy, "CONOUT$", "w", stderr);
        freopen_s(&dummy, "CONIN$",  "r", stdin);
    } else {
        freopen_s(&dummy, "NUL", "w", stdout);
        freopen_s(&dummy, "NUL", "w", stderr);
        freopen_s(&dummy, "NUL", "r", stdin);
    }
}
#endif

static std::unique_ptr<lumen::Application> _create_application(const lumen::LaunchArgs& p_args, lumen::ApplicationCreateInfo& info)
{
#if defined(LUMEN_EDITOR)
    if (!p_args.game) {
        info.window_title = "Lumen Editor";
        return std::make_unique<lumen::EditorApplication>();
    }
#endif

#if defined(LUMEN_DEV_TOOLS)
    info.window_title = p_args.pie ? "Lumen Game (PIE)" : "Lumen Game (Dev Tools)";
#else
    info.window_title = "Lumen Game";
#endif

    auto game = std::make_unique<lumen::GameApplication>();
    game->project_root = p_args.project;
    game->world_path = p_args.world;
    game->show_splash = !p_args.pie;
    game->splash_title = info.window_title;
    return game;
}

static int _run_app()
{
    SetUnhandledExceptionFilter(_tmp_crash);
    lumen::ApplicationCreateInfo info;
    info.width = 1280;
    info.height = 720;

    const lumen::LaunchArgs args = lumen::LaunchArgs::parse_command_line();
    info.debug = args.debug;

    auto app = _create_application(args, info);

    lumen::Error err = app->initialize(info);
    if (err == lumen::Error::OK) err = app->run();
    if (err != lumen::Error::OK) app->report_fatal_error(err);
    return err == lumen::Error::OK ? 0 : 1;
}

#if defined(LUMEN_CONSOLE)
int main()
{
    return _run_app();
}
#else
int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int)
{
    _attach_console_or_null();
    return _run_app();
}
#endif
