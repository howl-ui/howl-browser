#include <objbase.h>

#include "app/app.h"
#include "setup/install.h"

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR command_line, int show) {
  if (FAILED(OleInitialize(nullptr))) return 1;  // file dialogs and drag and drop need OLE, not just COM
  int result = 0;
  if (wcsstr(command_line, L"--uninstall")) result = howl::RunUninstaller(command_line);
  else result = howl::App::Get().Run(show);
  // Skips static destructors: worker threads and engine callbacks may still refer to App.
  ExitProcess(result);
}
