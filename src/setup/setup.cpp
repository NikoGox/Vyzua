// VyzuaSetup.exe - instalador por usuario (sin permisos de administrador).
//   VyzuaSetup.exe            asistente
//   VyzuaSetup.exe /S         instalacion silenciosa
//   Desinstalar.exe /U [/S]   desinstala (es una copia de este mismo ejecutable)
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>

#include <string>
#include <vector>

#include "../shell/ids.h"

using Microsoft::WRL::ComPtr;
using std::wstring;

static const wchar_t* kExts[] = {L".obj", L".stl", L".ply", L".off", L".glb", L".gltf", L".fbx", L".3mf", L".dae"};
static const wchar_t* kThumbKey = L"{e357fccd-a995-4576-b01f-234630154e96}";
static const wchar_t* kPreviewKey = L"{8895b1c6-b41f-4c1c-a562-0d564250836f}";
static const wchar_t* kClasses = L"Software\\Classes\\";
static const wchar_t* kProgId = L"Vyzua.Modelo";
static const wchar_t* kUninst = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Vyzua";
static const wchar_t* kHandlers = L"Software\\Microsoft\\Windows\\CurrentVersion\\PreviewHandlers";
static const wchar_t* kBackup = L"Software\\Vyzua\\Anterior";
static const wchar_t* kVersion = L"1.1.0";

// Todo lo que cambia entre esta version y la 1.0, que se llamaba "Vizua".
struct Names {
    const wchar_t *app, *progId, *thumb, *preview, *mainClass;
};
static const Names kNow = {L"Vyzua", kProgId, VYZUA_THUMB_CLSID, VYZUA_PREVIEW_CLSID, L"VyzuaMain"};
static const Names kOld = {L"Vizua", L"Vizua.Modelo", L"{5B0E6D0C-7C1B-4E0B-9C5E-2F6A8D41B7A1}", L"{5B0E6D0C-7C1B-4E0B-9C5E-2F6A8D41B7A2}", L"VizuaMain"};

// ---------------------------------------------------------------- utilidades

static bool g_regOk = true;
static void setStr(const wstring& key, const wchar_t* name, const wstring& v) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_SZ, v.c_str(), DWORD((v.size() + 1) * 2))) g_regOk = false;
}
static void setDword(const wstring& key, const wchar_t* name, DWORD v) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_DWORD, &v, 4)) g_regOk = false;
}
static bool getStr(HKEY root, const wstring& key, const wchar_t* name, wstring& out) {
    wchar_t b[2048];
    DWORD n = sizeof b;
    if (RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, b, &n)) return false;
    out = b;
    return true;
}
static void delTree(const wstring& key) { RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str()); }
static void delValue(const wstring& key, const wchar_t* name) { RegDeleteKeyValueW(HKEY_CURRENT_USER, key.c_str(), name); }
static void delIfEmpty(const wstring& key) {
    HKEY h;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &h)) return;
    DWORD k = 1, v = 1;
    RegQueryInfoKeyW(h, nullptr, nullptr, nullptr, &k, nullptr, nullptr, &v, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(h);
    if (!k && !v) RegDeleteKeyW(HKEY_CURRENT_USER, key.c_str());
}
static wstring folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}
static wstring selfPath() {
    wchar_t b[4096];
    GetModuleFileNameW(nullptr, b, 4096);
    return b;
}

// Un archivo en uso (el Explorador puede tener cargada la DLL) no se puede sobrescribir, pero si renombrar.
static void moveAway(const wstring& p) {
    if (DeleteFileW(p.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND) return;
    for (int i = 0; i < 100; i++) {
        wstring old = p + L"." + std::to_wstring(i) + L".viejo";
        if (MoveFileExW(p.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
    }
}
static void cleanOld(const wstring& dir) {
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.viejo").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do DeleteFileW((dir + L"\\" + fd.cFileName).c_str());
    while (FindNextFileW(h, &fd));
    FindClose(h);
}
static bool extract(int id, const wstring& to) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    if (!g) return false;
    moveAway(to);
    HANDLE h = CreateFileW(to.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = SizeofResource(nullptr, r), w = 0;
    bool ok = WriteFile(h, LockResource(g), n, &w, nullptr) && w == n;
    CloseHandle(h);
    return ok;
}
static void shortcut(const wstring& lnk, const wstring& target) {
    ComPtr<IShellLinkW> l;
    ComPtr<IPersistFile> f;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l)))) return;
    l->SetPath(target.c_str());
    l->SetDescription(L"Visor de modelos 3D");
    if (SUCCEEDED(l.As(&f))) f->Save(lnk.c_str(), TRUE);
}
static void closeRunning(const Names& n) {
    for (int i = 0; i < 50; i++) {
        HWND h = FindWindowW(n.mainClass, nullptr);
        if (!h) return;
        PostMessageW(h, WM_CLOSE, 0, 0);
        Sleep(60);
    }
}
static wstring startLink(const Names& n) { return folder(FOLDERID_Programs) + L"\\" + n.app + L".lnk"; }
static wstring deskLink(const Names& n) { return folder(FOLDERID_Desktop) + L"\\" + n.app + L".lnk"; }

// ---------------------------------------------------------------- registro

static void hook(const wstring& ext, const wchar_t* kind, const wchar_t* clsid) {
    wstring key = kClasses + ext + L"\\shellex\\" + kind, prev;
    // Recuerda el controlador que hubiera para devolverlo al desinstalar.
    if (getStr(HKEY_CURRENT_USER, key, nullptr, prev) && _wcsicmp(prev.c_str(), clsid)) setStr(kBackup, (ext + kind).c_str(), prev);
    setStr(key, nullptr, clsid);
}
static void unhook(const wstring& ext, const wchar_t* kind, const wchar_t* clsid, const wstring& backup) {
    wstring key = kClasses + ext + L"\\shellex\\" + kind, cur, prev;
    if (!getStr(HKEY_CURRENT_USER, key, nullptr, cur) || _wcsicmp(cur.c_str(), clsid)) return;  // ya es de otro programa
    if (getStr(HKEY_CURRENT_USER, backup, (ext + kind).c_str(), prev)) setStr(key, nullptr, prev);
    else delTree(key);
    delIfEmpty(kClasses + ext + L"\\shellex");
}

static void registerAll(const wstring& dir, const wstring& exe, const wstring& dll) {
    const wstring c = kClasses, thumb = c + L"CLSID\\" VYZUA_THUMB_CLSID, prev = c + L"CLSID\\" VYZUA_PREVIEW_CLSID;
    setStr(thumb, nullptr, L"Miniaturas de Vyzua");
    setDword(thumb, L"DisableProcessIsolation", 1);  // necesita la ruta del archivo; el dibujo va en un proceso aparte
    setStr(thumb + L"\\InprocServer32", nullptr, dll);
    setStr(thumb + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    setStr(prev, nullptr, L"Vista previa de Vyzua");
    setStr(prev, L"DisplayName", L"Vista previa de Vyzua");
    setStr(prev, L"AppID", L"{6d2b5079-2f0b-48dd-ab7f-97cec514d30b}");  // prevhost.exe de 64 bits
    setStr(prev + L"\\InprocServer32", nullptr, dll);
    setStr(prev + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    setStr(kHandlers, VYZUA_PREVIEW_CLSID, L"Vista previa de Vyzua");

    setStr(c + kProgId, nullptr, L"Modelo 3D");
    setStr(c + kProgId + L"\\DefaultIcon", nullptr, L"\"" + exe + L"\",0");
    setStr(c + kProgId + L"\\shell\\open\\command", nullptr, L"\"" + exe + L"\" \"%1\"");
    const wstring cap = L"Software\\Vyzua\\Capabilities";
    setStr(cap, L"ApplicationName", L"Vyzua");
    setStr(cap, L"ApplicationDescription", L"Visor de modelos 3D con miniaturas y vista previa");
    setStr(L"Software\\RegisteredApplications", L"Vyzua", cap);
    setStr(L"Software\\Microsoft\\Windows\\CurrentVersion\\App Paths\\Vyzua.exe", nullptr, exe);
    for (wstring e : kExts) {
        hook(e, kThumbKey, VYZUA_THUMB_CLSID);
        hook(e, kPreviewKey, VYZUA_PREVIEW_CLSID);
        setStr(c + e + L"\\OpenWithProgids", kProgId, L"");
        setStr(cap + L"\\FileAssociations", e.c_str(), kProgId);
        // Solo se asocia al doble clic lo que no tenga ya un programa.
        wstring cur;
        if (!getStr(HKEY_CLASSES_ROOT, e, nullptr, cur) || cur.empty()) setStr(c + e, nullptr, kProgId);
    }
    const wstring un = L"\"" + dir + L"\\Desinstalar.exe\" /U";
    setStr(kUninst, L"DisplayName", L"Vyzua");
    setStr(kUninst, L"DisplayVersion", kVersion);
    setStr(kUninst, L"Publisher", L"Zerberus Softwork");
    setStr(kUninst, L"DisplayIcon", exe);
    setStr(kUninst, L"InstallLocation", dir);
    setStr(kUninst, L"UninstallString", un);
    setStr(kUninst, L"QuietUninstallString", un + L" /S");
    setDword(kUninst, L"NoModify", 1);
    setDword(kUninst, L"NoRepair", 1);
    setDword(kUninst, L"EstimatedSize", 4096);
}

static void unregisterAll(const Names& n) {
    const wstring c = kClasses, app = n.app, own = L"Software\\" + app;
    for (wstring e : kExts) {
        unhook(e, kThumbKey, n.thumb, own + L"\\Anterior");
        unhook(e, kPreviewKey, n.preview, own + L"\\Anterior");
        delValue(c + e + L"\\OpenWithProgids", n.progId);
        delIfEmpty(c + e + L"\\OpenWithProgids");
        wstring cur;
        if (getStr(HKEY_CURRENT_USER, c + e, nullptr, cur) && cur == n.progId) delValue(c + e, nullptr);
        delIfEmpty(c + e);
    }
    const wstring cv = L"Software\\Microsoft\\Windows\\CurrentVersion\\";
    delTree(c + L"CLSID\\" + n.thumb);
    delTree(c + L"CLSID\\" + n.preview);
    delTree(c + n.progId);
    delValue(kHandlers, n.preview);
    delValue(L"Software\\RegisteredApplications", n.app);
    delTree(cv + L"App Paths\\" + app + L".exe");
    delTree(cv + L"Uninstall\\" + app);
    delTree(own);
}

// ---------------------------------------------------------------- acciones

static wstring installDir(const Names& n = kNow) { return folder(FOLDERID_LocalAppData) + L"\\Programs\\" + n.app; }
static void remove(const Names& n);

static bool install(bool desktop, wstring& error) {
    wstring dir = installDir(), exe = dir + L"\\Vyzua.exe", dll = dir + L"\\VyzuaShell.dll", un = dir + L"\\Desinstalar.exe";
    if (GetFileAttributesW(deskLink(kOld).c_str()) != INVALID_FILE_ATTRIBUTES) desktop = true;
    remove(kOld);  // quita la version "Vizua" y devuelve lo que ella habia sustituido
    closeRunning(kNow);
    int mk = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (mk && mk != ERROR_ALREADY_EXISTS && mk != ERROR_FILE_EXISTS) {
        error = L"No se pudo crear la carpeta " + dir;
        return false;
    }
    cleanOld(dir);
    if (!extract(101, exe) || !extract(102, dll)) {
        error = L"No se pudieron copiar los archivos en " + dir;
        return false;
    }
    if (_wcsicmp(selfPath().c_str(), un.c_str())) {
        moveAway(un);
        if (!CopyFileW(selfPath().c_str(), un.c_str(), FALSE)) {
            error = L"No se pudo copiar el desinstalador.";
            return false;
        }
    }
    registerAll(dir, exe, dll);
    if (!g_regOk) {
        error = L"No se pudo escribir en el registro de Windows.";
        return false;
    }
    shortcut(startLink(kNow), exe);
    if (desktop) shortcut(deskLink(kNow), exe);
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, nullptr, nullptr);
    return true;
}

static void remove(const Names& n) {
    const wstring dir = installDir(n), app = n.app;
    if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    closeRunning(n);
    unregisterAll(n);
    DeleteFileW(startLink(n).c_str());
    DeleteFileW(deskLink(n).c_str());
    for (const wstring& f : {L"\\" + app + L".exe", L"\\" + app + L"Shell.dll", wstring(L"\\Desinstalar.exe")}) {
        for (int i = 0; i < 20 && !DeleteFileW((dir + f).c_str()) && GetLastError() == ERROR_ACCESS_DENIED; i++) Sleep(50);
        moveAway(dir + f);  // si el Explorador aun la tiene cargada queda como .viejo
    }
    cleanOld(dir);
    RemoveDirectoryW(dir.c_str());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST | SHCNF_FLUSH, nullptr, nullptr);
}

static int dialog(const wchar_t* head, const wchar_t* body, std::vector<TASKDIALOG_BUTTON> btns, const wchar_t* check, BOOL* checked,
                  bool cancel, PCWSTR icon = nullptr) {
    TASKDIALOGCONFIG c{sizeof c};
    c.hInstance = GetModuleHandleW(nullptr);
    c.pszWindowTitle = L"Vyzua";
    c.pszMainInstruction = head;
    c.pszContent = body;
    c.dwFlags = TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    if (icon) c.pszMainIcon = icon;
    else c.pszMainIcon = MAKEINTRESOURCEW(1);
    if (btns.empty()) c.dwFlags &= ~TDF_USE_COMMAND_LINKS;
    c.cButtons = UINT(btns.size());
    c.pButtons = btns.data();
    c.dwCommonButtons = cancel ? TDCBF_CANCEL_BUTTON : TDCBF_CLOSE_BUTTON;
    c.pszVerificationText = check;
    if (checked && *checked) c.dwFlags |= TDF_VERIFICATION_FLAG_CHECKED;
    int b = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&c, &b, nullptr, checked))) return IDCANCEL;
    return b;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool silent = false, un = false, fromTemp = false;
    for (int i = 1; i < argc; i++) {
        if (!_wcsicmp(argv[i], L"/S")) silent = true;
        else if (!_wcsicmp(argv[i], L"/U")) un = true;
        else if (!_wcsicmp(argv[i], L"/T")) fromTemp = true;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    if (un) {
        if (!fromTemp) {
            if (!silent) {
                TASKDIALOG_BUTTON b[] = {{100, L"Desinstalar\nQuita Vyzua, sus miniaturas y la vista previa. Tus modelos no se tocan."}};
                if (dialog(L"¿Desinstalar Vyzua?", nullptr, {b, b + 1}, nullptr, nullptr, true) != 100) return 0;
            }
            // Un ejecutable no puede borrarse a si mismo: continua desde una copia temporal.
            wchar_t tmp[MAX_PATH + 1];
            GetTempPathW(MAX_PATH, tmp);
            wstring copy = wstring(tmp) + L"VyzuaDesinstalar.exe";
            if (!CopyFileW(selfPath().c_str(), copy.c_str(), FALSE)) return 1;
            wstring cmd = L"\"" + copy + L"\" /U /T" + (silent ? L" /S" : L"");
            STARTUPINFOW si{sizeof si};
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(copy.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, tmp, &si, &pi)) return 1;
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return 0;
        }
        remove(kNow);
        if (!silent) dialog(L"Vyzua se ha desinstalado", nullptr, {}, nullptr, nullptr, false);
        return 0;
    }

    BOOL desk = FALSE;
    if (!silent) {
        TASKDIALOG_BUTTON b[] = {{100, L"Instalar\nSolo para tu usuario; no necesita permisos de administrador."}};
        int r = dialog(L"Instalar Vyzua",
                       L"Visor de modelos 3D con miniaturas y vista previa en el Explorador.\n\n"
                       L"Formatos: OBJ, STL, PLY, OFF, GLB, GLTF, FBX, 3MF y DAE.",
                       {b, b + 1}, L"Crear un acceso directo en el escritorio", &desk, true);
        if (r != 100) return 0;
    }
    wstring error;
    if (!install(desk, error)) {
        if (!silent) dialog(L"No se pudo instalar Vyzua", error.c_str(), {}, nullptr, nullptr, false, TD_ERROR_ICON);
        return 1;
    }
    if (!silent) {
        TASKDIALOG_BUTTON b[] = {{100, L"Abrir Vyzua"}};
        int r = dialog(L"Vyzua está instalado",
                       L"Las miniaturas aparecen en el Explorador con iconos medianos o más grandes. "
                       L"Para la vista previa, activa Ver > Mostrar > Panel de vista previa (Alt+P).",
                       {b, b + 1}, nullptr, nullptr, false);
        if (r == 100) ShellExecuteW(nullptr, L"open", (installDir() + L"\\Vyzua.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
    return 0;
}
