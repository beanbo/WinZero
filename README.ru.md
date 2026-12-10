<div align="center">
  <h1>WinZero</h1>
  <p>
    <a href="README.md">English</a> &nbsp;|&nbsp;
    <strong>Русский</strong>
  </p>
  <p>
    <strong>Набор для создания мгновенных нативных C++20 приложений под Windows 11</strong><br/>
    ~40 мс холодный старт · ~312 КБ один <code>.exe</code> · 0% GPU · Без WebView2 / Electron / VC++ Redist
  </p>
  <p>
    <img src="https://img.shields.io/badge/C%2B%2B20-Win32%20%2B%20DirectWrite-1b263b?style=for-the-badge" alt="C++20 Win32" />
    <img src="https://img.shields.io/badge/Старт-~40%20мс-10b981?style=for-the-badge" alt="40ms launch" />
    <img src="https://img.shields.io/badge/Минимум%20EXE-312%20КБ-38bdf8?style=for-the-badge" alt="312 KB EXE" />
    <img src="https://img.shields.io/badge/Лицензия-MIT-6366f1?style=for-the-badge" alt="MIT License" />
  </p>
</div>

---

**WinZero** упаковывает инженерные подходы к мгновенному запуску приложений Windows, проверенные в **[FastMD](https://github.com/beanbo/FastMD)** и **[DotaHelper](https://github.com/beanbo/DotaHelper)**, в компактный переиспользуемый C++20 micro-kit: CMake-обвязку, тонкое ядро, подключаемые модули, честный бенчмарк и гайд для ИИ-агентов.

Вместо 100 МБ Chromium и +200 мс на инициализацию D3D11/WinUI перед первым кадром WinZero даёт скорость чистого Win32 с современным видом Windows 11 из коробки.

## Измеренные показатели

Замеры на Windows 11 (Ryzen 9 7950X, Defender RTP включён) через `python bench\bench.py run ... --runs 10` (`CreateProcessW` → первый отрисованный кадр после `DwmFlush`):

| Цель сборки | Размер на диске | Медиана от клика (`Wall`) | Внутри процесса (`wWinMain` → `DwmFlush`) | Пик ОЗУ | Обязательные DLL на старте |
|---|---:|---:|---:|---:|---|
| **`WinZeroMinimal.exe`** (только `core`) | **312.5 КБ** | **39.8 мс** | **14.8 мс** | **3.5 МБ** | `USER32`, `GDI32`, `dwmapi`, `KERNEL32` |
| **`WinZeroShowcase.exe`** (все 5 модулей) | **514.0 КБ** | **41.7 мс** | **15.3 мс** | **4.5 МБ** | + `ADVAPI32` (остальное под `/DELAYLOAD`) |
| **`WinZeroShowcase-Setup.exe`** (установщик) | **653.0 КБ** | — | — | — | Самораспаковывающийся per-user setup без прав админа |

## За счёт чего WinZero открывается мгновенно

`cmake/WinZeroApp.cmake` и `wz::AppWindow` автоматически соблюдают законы быстрого старта из исследования FastMD:

1. **Первый кадр строго на CPU (`DirectWrite -> GDI 32-bpp DIB`)** — без Direct2D, Direct3D и создания GPU-устройства до кадра 0 (экономия ~150–250 мс).
2. **Разделение Hot (`/O2`) / Cold (`/O1`) и ленивые DLL** — Windows Defender берёт ~1.2–1.9 мс на каждый МБ `.exe` в `CreateProcessW`. `winzero_add_app()` собирает холодный код с `/O1`, статическим CRT `/MT`, `/LTCG /OPT:REF /OPT:ICF`, а `winzero_add_lazy_dll()` выносит тяжёлые подсистемы из `.exe`.
3. **Строгий двухфазный запуск** — `ImmDisableIME(0)` экономит 12–35 мс на активации TSF/IME; `DWMWA_TRANSITIONS_FORCEDISABLED` убирает анимацию появления (+40–80 мс); в `OnAfterFirstFrame()` уже после показа окна поднимаются STA COM, `ITfThreadMgr` (возвращает переключение раскладки `Ctrl+Shift` / `Alt+Shift` в полях ввода!), трей, сокеты и фоновые потоки.
4. **Автоматический `/DELAYLOAD`** — `dwrite`, `ole32`, `shell32`, `imm32`, `uxtheme`, `bcrypt`, `windowscodecs`, `winhttp`, `ws2_32`, `iphlpapi`, `oleaut32` подгружаются только при реальном обращении.
5. **Встроенный `--bench` контроллер скорости** — каждый бинарник на WinZero поддерживает `--bench --bench-out=<json>` с честным замером после `DwmFlush`.

## Архитектура и подключаемые модули

Неподключённые модули весят **0 байт** в итоговом `.exe`.

| Модуль | Заголовок | Что даёт |
|---|---|---|
| `winzero::core` *(всегда)* | `winzero/winzero.h` | `wz::AppWindow` (двухфазный старт, PerMonitorV2 DPI, Mica, тёмная/светлая рамка, single-instance, `PostToUi`, `--bench`), `wz::Canvas` (DWrite ClearType + CJK, SDF-фигуры со сглаживанием, клип-стек, блит BGRA-картинок и QR), `wz::UiContext` (карточки, кнопки, табы, тумблеры, бейджи, тосты, тултипы), `wz::NativeEditHost`, `wz::Platform` (UTF-8, QPC, атомарный I/O, CNG SHA-256/SHA-1, буфер обмена) |
| `winzero::tray` | `winzero/tray.h` | `wz::TrayIcon` (иконка в трее, контекстное меню, уведомления), `wz::ParseHotkey` и `wz::GlobalHotkey` |
| `winzero::images` | `winzero/images.h` | Отложенный WIC декодер/кодер PNG/JPEG/WebP + быстрый CPU-ресайз `ResizeBgra` |
| `winzero::settings` | `winzero/settings.h` | Атомарный UTF-8 INI-стор в `%LOCALAPPDATA%\<App>`, хелперы HKCU-реестра, автозагрузка Windows, телеметрия CPU/RAM/uptime `GetResourceStats` |
| `winzero::updater` | `winzero/updater.h` | Проверка GitHub Releases через WinHTTP (без OpenSSL) + проверка SHA-256 через `bcrypt` + тихий запуск установщика |
| `winzero::net_lan` | `winzero/net_lan.h` | Встроенный WinSock2 HTTP/1.1 + WebSocket (RFC 6455) сервер, поиск LAN IPv4 (отсекает VPN/Tailscale/WSL/Docker), проверка порта Windows Firewall через COM + открытие по UAC через `netsh`, генератор QR-кодов (`qrcodegen`) |
| `modules/installer/` | `winzero_add_setup()` / `AppSetup.iss.in` | Per-user самораспаковывающийся C++ `Setup.exe` без прав админа и без MSIX + шаблон Inno Setup 6 |

## Быстрый старт

### 1. Сборка WinZero и примера Showcase

Требуется Visual Studio 2022+ с компонентом **Разработка классических приложений на C++** (CMake и Ninja входят в комплект).

```powershell
pwsh -NoProfile -File build.ps1 -Config Release
python bench\bench.py run build\Release\WinZeroMinimal.exe build\Release\WinZeroShowcase.exe --runs 10
```

### 2. Создать новое приложение одной командой

```powershell
pwsh -NoProfile -File scripts\new-app.ps1 -Name MyTool -Dest C:\Main\Projects\MyTool -Modules tray,settings
pwsh -NoProfile -File C:\Main\Projects\MyTool\build.ps1 -Config Release
```

### 3. Подключение через CMake (`FetchContent` или локальная копия)

```cmake
include(FetchContent)
FetchContent_Declare(
    winzero
    GIT_REPOSITORY https://github.com/beanbo/WinZero.git
    GIT_TAG main
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(winzero)
winzero_init_toolchain()

winzero_add_app(MyTool
    NAME "MyTool"
    VERSION 0.1.0
    HOT_SOURCES  src/main.cpp
    COLD_SOURCES src/settings_panel.cpp
    MODULES      tray settings updater
)
```

## Работа с ИИ-агентами

См. [AGENT_GUIDE.md](AGENT_GUIDE.md) — краткий свод правил сборки, разделения Фазы 1 / Фазы 2, шпаргалка по модулям и обязательная проверка через `bench.py`.

## Лицензия

MIT — см. [LICENSE](LICENSE). В `third_party/qrcodegen` включена MIT-библиотека `qrcodegen` (Project Nayuki), которая компилируется только при подключении модуля `winzero::net_lan`.
