/* dll.c - IExplorerCommand handler for the Windows 11 context menu.
 *
 * Registered through the sparse package manifest (package/AppxManifest.xml)
 * for Directory and Directory\Background. Pure C COM: hand-built vtables.
 */
#include "common.h"

/* {7C2B4E91-3A6D-4F58-9E1B-2D8C5A0F6B13} - must match AppxManifest.xml */
static const CLSID CLSID_CopilotHere =
    { 0x7c2b4e91, 0x3a6d, 0x4f58, { 0x9e, 0x1b, 0x2d, 0x8c, 0x5a, 0x0f, 0x6b, 0x13 } };

/* {4C96BE40-915C-11CF-99D3-00AA004AE837} */
static const GUID SID_TopLevelBrowser_ =
    { 0x4c96be40, 0x915c, 0x11cf, { 0x99, 0xd3, 0x00, 0xaa, 0x00, 0x4a, 0xe8, 0x37 } };

static HMODULE g_hModule;
static LONG    g_cRef;          /* live objects + server locks */

/* ------------------------------------------------------------------ */
/* Command object: IExplorerCommand + IObjectWithSite                 */
/* ------------------------------------------------------------------ */

typedef struct CopilotCommand {
    IExplorerCommand cmd;       /* must be first */
    IObjectWithSite  ows;
    LONG             ref;
    IUnknown        *site;
} CopilotCommand;

#define FROM_CMD(p) ((CopilotCommand *)(p))
#define FROM_OWS(p) CONTAINING_RECORD((p), CopilotCommand, ows)

static HRESULT STDMETHODCALLTYPE Cmd_QueryInterface(
    _In_ IExplorerCommand *p, _In_ REFIID riid, _COM_Outptr_ void **ppv)
{
    CopilotCommand *self = FROM_CMD(p);
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IExplorerCommand))
        *ppv = &self->cmd;
    else if (IsEqualIID(riid, &IID_IObjectWithSite))
        *ppv = &self->ows;
    else {
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&self->ref);
    return S_OK;
}

static ULONG STDMETHODCALLTYPE Cmd_AddRef(_In_ IExplorerCommand *p)
{
    return (ULONG)InterlockedIncrement(&FROM_CMD(p)->ref);
}

static ULONG STDMETHODCALLTYPE Cmd_Release(_In_ IExplorerCommand *p)
{
    CopilotCommand *self = FROM_CMD(p);
    LONG r = InterlockedDecrement(&self->ref);
    if (r == 0) {
        if (self->site) IUnknown_Release(self->site);
        HeapFree(GetProcessHeap(), 0, self);
        InterlockedDecrement(&g_cRef);
    }
    return (ULONG)r;
}

static HRESULT STDMETHODCALLTYPE Cmd_GetTitle(
    _In_ IExplorerCommand *p, _In_opt_ IShellItemArray *psia,
    _Outptr_result_z_ _Result_nullonfailure_ LPWSTR *ppsz)
{
    (void)p; (void)psia;
    return SHStrDupW(APP_TITLE, ppsz);
}

static HRESULT STDMETHODCALLTYPE Cmd_GetIcon(
    _In_ IExplorerCommand *p, _In_opt_ IShellItemArray *psia,
    _Outptr_result_z_ _Result_nullonfailure_ LPWSTR *ppsz)
{
    WCHAR path[MAX_PATH + 16];
    DWORD n = GetModuleFileNameW(g_hModule, path, MAX_PATH);
    (void)p; (void)psia;
    *ppsz = NULL;
    if (n == 0 || n >= MAX_PATH) return E_FAIL;
    StringCchPrintfW(path + n, ARRAYSIZE(path) - n, L",-%d", IDI_APP);
    return SHStrDupW(path, ppsz);
}

static HRESULT STDMETHODCALLTYPE Cmd_GetToolTip(
    _In_ IExplorerCommand *p, _In_opt_ IShellItemArray *psia,
    _Outptr_result_z_ _Result_nullonfailure_ LPWSTR *ppsz)
{
    (void)p; (void)psia;
    *ppsz = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE Cmd_GetCanonicalName(
    _In_ IExplorerCommand *p, _Out_ GUID *pguid)
{
    (void)p;
    *pguid = CLSID_CopilotHere;
    return S_OK;
}

/* Visible only for exactly one real file-system folder (not zip, not virtual). */
static HRESULT STDMETHODCALLTYPE Cmd_GetState(
    _In_ IExplorerCommand *p, _In_opt_ IShellItemArray *psia,
    BOOL fOkToBeSlow, _Out_ EXPCMDSTATE *pState)
{
    const SFGAOF need = SFGAO_FOLDER | SFGAO_FILESYSTEM;
    (void)p; (void)fOkToBeSlow;

    *pState = ECS_ENABLED;
    if (psia) {
        DWORD count = 0;
        IShellItem *item = NULL;
        SFGAOF attrs = 0;

        if (FAILED(IShellItemArray_GetCount(psia, &count)) || count != 1 ||
            FAILED(IShellItemArray_GetItemAt(psia, 0, &item))) {
            *pState = ECS_HIDDEN;
            return S_OK;
        }
        IShellItem_GetAttributes(item, need | SFGAO_STREAM, &attrs);
        IShellItem_Release(item);
        if ((attrs & need) != need || (attrs & SFGAO_STREAM))
            *pState = ECS_HIDDEN;
    }
    return S_OK;
}

/* Selected folder, or (background click) the folder Explorer is showing. */
_Check_return_
static HRESULT GetTargetFolder(
    _In_ CopilotCommand *self, _In_opt_ IShellItemArray *psia,
    _Outptr_result_z_ _Result_nullonfailure_ PWSTR *out)
{
    HRESULT hr = E_FAIL;
    IShellItem *item = NULL;
    PWSTR path = NULL;

    *out = NULL;
    if (psia) {
        DWORD count = 0;
        if (SUCCEEDED(IShellItemArray_GetCount(psia, &count)) && count > 0)
            hr = IShellItemArray_GetItemAt(psia, 0, &item);
    }
    if (!item && self->site) {
        IShellBrowser *sb = NULL;
        IShellView    *sv = NULL;
        IFolderView   *fv = NULL;

        hr = IUnknown_QueryService(self->site, &SID_TopLevelBrowser_, &IID_IShellBrowser, (void **)&sb);
        if (SUCCEEDED(hr)) hr = IShellBrowser_QueryActiveShellView(sb, &sv);
        if (SUCCEEDED(hr)) hr = IShellView_QueryInterface(sv, &IID_IFolderView, (void **)&fv);
        if (SUCCEEDED(hr)) hr = IFolderView_GetFolder(fv, &IID_IShellItem, (void **)&item);

        if (fv) IFolderView_Release(fv);
        if (sv) IShellView_Release(sv);
        if (sb) IShellBrowser_Release(sb);
    }
    if (item) {
        hr = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path);
        IShellItem_Release(item);
    }
    if (SUCCEEDED(hr) && path) {
        *out = path;
        return S_OK;
    }
    CoTaskMemFree(path);
    return FAILED(hr) ? hr : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE Cmd_Invoke(
    _In_ IExplorerCommand *p, _In_opt_ IShellItemArray *psia, _In_opt_ IBindCtx *pbc)
{
    PWSTR folder = NULL;
    HRESULT hr;
    (void)pbc;

    hr = GetTargetFolder(FROM_CMD(p), psia, &folder);
    if (SUCCEEDED(hr)) {
        hr = LaunchCopilotInFolder(folder);
        CoTaskMemFree(folder);
    }
    if (FAILED(hr)) ReportLaunchError(hr);
    return hr;
}

static HRESULT STDMETHODCALLTYPE Cmd_GetFlags(
    _In_ IExplorerCommand *p, _Out_ EXPCMDFLAGS *pFlags)
{
    (void)p;
    *pFlags = ECF_DEFAULT;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Cmd_EnumSubCommands(
    _In_ IExplorerCommand *p, _COM_Outptr_ IEnumExplorerCommand **ppEnum)
{
    (void)p;
    *ppEnum = NULL;
    return E_NOTIMPL;
}

static const IExplorerCommandVtbl g_cmdVtbl = {
    .QueryInterface   = Cmd_QueryInterface,
    .AddRef           = Cmd_AddRef,
    .Release          = Cmd_Release,
    .GetTitle         = Cmd_GetTitle,
    .GetIcon          = Cmd_GetIcon,
    .GetToolTip       = Cmd_GetToolTip,
    .GetCanonicalName = Cmd_GetCanonicalName,
    .GetState         = Cmd_GetState,
    .Invoke           = Cmd_Invoke,
    .GetFlags         = Cmd_GetFlags,
    .EnumSubCommands  = Cmd_EnumSubCommands,
};

/* IObjectWithSite - delegates IUnknown to the primary interface */

static HRESULT STDMETHODCALLTYPE Ows_QueryInterface(
    _In_ IObjectWithSite *p, _In_ REFIID riid, _COM_Outptr_ void **ppv)
{
    return Cmd_QueryInterface(&FROM_OWS(p)->cmd, riid, ppv);
}

static ULONG STDMETHODCALLTYPE Ows_AddRef(_In_ IObjectWithSite *p)
{
    return Cmd_AddRef(&FROM_OWS(p)->cmd);
}

static ULONG STDMETHODCALLTYPE Ows_Release(_In_ IObjectWithSite *p)
{
    return Cmd_Release(&FROM_OWS(p)->cmd);
}

static HRESULT STDMETHODCALLTYPE Ows_SetSite(
    _In_ IObjectWithSite *p, _In_opt_ IUnknown *site)
{
    CopilotCommand *self = FROM_OWS(p);
    if (site) IUnknown_AddRef(site);
    if (self->site) IUnknown_Release(self->site);
    self->site = site;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE Ows_GetSite(
    _In_ IObjectWithSite *p, _In_ REFIID riid, _COM_Outptr_ void **ppv)
{
    CopilotCommand *self = FROM_OWS(p);
    HRESULT hr;
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!self->site) return E_FAIL;
    hr = IUnknown_QueryInterface(self->site, riid, ppv);
    if (FAILED(hr)) *ppv = NULL;
    return hr;
}

static const IObjectWithSiteVtbl g_owsVtbl = {
    .QueryInterface = Ows_QueryInterface,
    .AddRef         = Ows_AddRef,
    .Release        = Ows_Release,
    .SetSite        = Ows_SetSite,
    .GetSite        = Ows_GetSite,
};

/* ------------------------------------------------------------------ */
/* Class factory (static singleton)                                   */
/* ------------------------------------------------------------------ */

static HRESULT STDMETHODCALLTYPE CF_QueryInterface(
    _In_ IClassFactory *p, _In_ REFIID riid, _COM_Outptr_ void **ppv)
{
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IClassFactory)) {
        *ppv = p;
        IClassFactory_AddRef(p);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE CF_AddRef(_In_ IClassFactory *p)  { (void)p; InterlockedIncrement(&g_cRef); return 2; }
static ULONG STDMETHODCALLTYPE CF_Release(_In_ IClassFactory *p) { (void)p; InterlockedDecrement(&g_cRef); return 1; }

static HRESULT STDMETHODCALLTYPE CF_CreateInstance(
    _In_ IClassFactory *p, _In_opt_ IUnknown *outer,
    _In_ REFIID riid, _COM_Outptr_ void **ppv)
{
    CopilotCommand *obj;
    HRESULT hr;
    (void)p;

    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;

    obj = (CopilotCommand *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *obj);
    if (!obj) return E_OUTOFMEMORY;
    obj->cmd.lpVtbl = &g_cmdVtbl;
    obj->ows.lpVtbl = &g_owsVtbl;
    obj->ref = 1;
    InterlockedIncrement(&g_cRef);

    hr = Cmd_QueryInterface(&obj->cmd, riid, ppv);
    Cmd_Release(&obj->cmd);
    return hr;
}

static HRESULT STDMETHODCALLTYPE CF_LockServer(_In_ IClassFactory *p, BOOL lock)
{
    (void)p;
    if (lock) InterlockedIncrement(&g_cRef); else InterlockedDecrement(&g_cRef);
    return S_OK;
}

static const IClassFactoryVtbl g_cfVtbl = {
    .QueryInterface = CF_QueryInterface,
    .AddRef         = CF_AddRef,
    .Release        = CF_Release,
    .CreateInstance = CF_CreateInstance,
    .LockServer     = CF_LockServer,
};

static IClassFactory g_factory = { &g_cfVtbl };

/* ------------------------------------------------------------------ */
/* DLL exports                                                        */
/* ------------------------------------------------------------------ */

BOOL WINAPI DllMain(_In_ HINSTANCE hinst, _In_ DWORD reason, _In_opt_ LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) g_hModule = hinst;
    return TRUE;
}

_Use_decl_annotations_
STDAPI DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    if (!ppv) return E_POINTER;
    *ppv = NULL;
    if (!IsEqualCLSID(rclsid, &CLSID_CopilotHere)) return CLASS_E_CLASSNOTAVAILABLE;
    return CF_QueryInterface(&g_factory, riid, ppv);
}

_Use_decl_annotations_
STDAPI DllCanUnloadNow(void)
{
    return g_cRef == 0 ? S_OK : S_FALSE;
}
