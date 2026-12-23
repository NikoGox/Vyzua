// Prueba el registro del instalador y la migracion desde "Vizua" en una rama aislada.
#define wWinMain setupMain
#include "../src/setup/setup.cpp"
#undef wWinMain
#include <cstdio>

static int bad = 0;
static void is(const wchar_t* what, const wstring& key, const wchar_t* name, const wchar_t* want) {
    wstring v;
    bool has = getStr(HKEY_CURRENT_USER, key, name, v), ok = want ? has && v == want : !has;
    if (!ok) bad++;
    printf("%s  %ls\n", ok ? "ok   " : "FALLO", what);
}
int main() {
    const wchar_t* box = L"Software\\VyzuaPrueba";
    HKEY k;
    RegDeleteTreeW(HKEY_CURRENT_USER, box);
    if (RegCreateKeyExW(HKEY_CURRENT_USER, box, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &k, nullptr) || RegOverridePredefKey(HKEY_CURRENT_USER, k)) return 2;
    const wstring c = kClasses, stl = c + L".stl\\shellex\\" + kThumbKey, ply = c + L".ply\\shellex\\" + kThumbKey;
    // Estado que dejo Vizua 1.0 sobre un STL que ya tenia miniaturas de otro programa.
    setStr(stl, nullptr, kOld.thumb), setStr(ply, nullptr, kOld.thumb), setStr(c + L".ply", nullptr, kOld.progId);
    setStr(L"Software\\Vizua\\Anterior", (wstring(L".stl") + kThumbKey).c_str(), L"{OTRO}");
    setStr(c + L"CLSID\\" + kOld.thumb, nullptr, L"x"), setStr(kHandlers, kOld.preview, L"x");
    unregisterAll(kOld);
    is(L"STL vuelve al otro programa", stl, nullptr, L"{OTRO}");
    is(L"PLY queda libre", ply, nullptr, nullptr);
    is(L"CLSID antiguo borrado", c + L"CLSID\\" + kOld.thumb, nullptr, nullptr);
    is(L"vista previa antigua borrada", kHandlers, kOld.preview, nullptr);
    registerAll(L"D", L"E", L"L");
    registerAll(L"D", L"E", L"L");  // reinstalar encima no debe perder la copia
    is(L"STL usa Vyzua", stl, nullptr, kNow.thumb);
    is(L"PLY usa Vyzua", ply, nullptr, kNow.thumb);
    is(L"DLL registrada", c + L"CLSID\\" + kNow.thumb + L"\\InprocServer32", nullptr, L"L");
    unregisterAll(kNow);
    is(L"al desinstalar, STL vuelve al otro programa", stl, nullptr, L"{OTRO}");
    is(L"y PLY queda libre", ply, nullptr, nullptr);
    is(L"sin restos en Aplicaciones", kUninst, L"DisplayName", nullptr);
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegCloseKey(k);
    RegDeleteTreeW(HKEY_CURRENT_USER, box);
    printf("%d fallos\n", bad);
    return bad;
}
