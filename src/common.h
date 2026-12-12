/* common.h - shared declarations for CopilotHere (pure C, Win32/COM) */
#pragma once

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#define COBJMACROS      /* C-style IFoo_Method(p, ...) helpers */
#define CONST_VTABLE    /* lpVtbl is const -> vtables live in .rdata */

#include <windows.h>
#include <sal.h>
#include <ole2.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <strsafe.h>

#define APP_TITLE L"Open in GitHub Copilot"
#define IDI_APP   101   /* keep in sync with res.rc */

/* launch.c */
_Check_return_
HRESULT LaunchCopilotInFolder(_In_z_ PCWSTR folder);
void    ReportLaunchError(_In_ HRESULT hr);
