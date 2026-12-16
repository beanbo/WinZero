# WinZero

[English](README.md) · [Проверки Windows](https://github.com/beanbo/WinZero/actions/workflows/test.yml) · [API](docs/api.md) · [Переход с 0.1](docs/migration.md)

WinZero — набор библиотек C++20 для Windows 11. Desktop выводит первый кадр через DirectWrite и GDI в буфер на CPU. Консольная программа может использовать те же функции времени, файлов и задач без оконной библиотеки. Пример с SDL3 и Direct3D 12 имеет статус Preview. Поддерживаемая конфигурация — один монитор. Перенос между экранами с разным DPI остаётся экспериментальным. Обновления устанавливаются вручную после сверки SHA-256.

**WinZero 1.2** использует C++23 для реализации и сохраняет совместимость 21 заголовка с C++20. Для Windows 11 x64 нужны Visual Studio 2022 17.14 с разработкой классических приложений на C++, CMake, Ninja, PowerShell 7 и Python 3.10 или новее. Для подключения готового SDK достаточно MSVC, без LLVM и Boost. [Переход с 1.1](docs/migration.md).

В профиле выпуска используются clang-cl и LLD 23.1.7 с Microsoft STL 14.44. Укажите в `WINZERO_LLVM_BIN` папку bin LLVM, а в `WINZERO_BOOST_ROOT` каталог исходников Boost 1.88.0. С Boost таблица проверяет номера строк в плоском хеш-множестве, без него — в отсортированном массиве. Чтобы загрузить оба комплекта со сверкой SHA-256, один раз выполните `./tools/prepare-dependencies.ps1` в текущем сеансе PowerShell с 7-Zip и CMake в PATH. Для автономной сборки на MSVC используйте `./build.ps1 -Toolchain MSVC` с режимом C++23 Preview.

## Просмотрщик журналов

Откройте UTF-8 журнал или перетащите файл в окно. Первую страницу можно прокручивать во время индексации. Ctrl+F переводит фокус в поиск, Enter применяет фильтр, F4 меняет порядок строк. В первом столбце остаётся исходный номер записи. До 4 МиБ на строку, до 16 777 216 строк. [Пример и контракт SDK](docs/log-viewer.md).

```powershell
./build.ps1 -Config Release
python bench/logdata.py build/log-demo
./build/Clang/Release/WinZeroLogViewer.exe build/log-demo/million.log
```

## Создание приложения

Выполните из каталога WinZero в PowerShell. Каталог проекта должен быть новым или пустым.

```powershell
./scripts/new-app.ps1 -Name Reader -Dest ../Reader -Profile Desktop -Modules tray,settings
../Reader/build.ps1 -Config Release -Setup
python bench/bench.py run ../Reader/build/Release/Reader.exe --runs 10 --phase2
```

Скрипт копирует поиск Visual Studio в созданный проект. Путь к локальному SDK хранится в исключённом из Git файле `.winzero-local`. Для переопределения есть параметр `-WinZeroDir`. Консольному проекту подходит `-Profile Headless`. Для `-Profile Realtime` дополнительно нужны пакет SDL3 для CMake, компилятор DXC из Windows SDK и Python. Остальные варианты описаны в [рецептах](docs/recipes.md).

## Сборка и проверка

```powershell
./build.ps1 -Config Release
./tools/msvc.cmd python tests/verify.py build/Clang/Release --config Release
./build.ps1 -Config Debug
./tools/msvc.cmd python tests/verify.py build/Clang/Debug --config Debug
./build.ps1 -Config Release -Sdk
./tools/msvc.cmd cmake --install build/ClangSdk/Release --prefix build/sdk
```

Для GUI нужен интерактивный сеанс Windows. Проверки включают отказы стенда, остановку под нагрузкой, сравнение пикселей и содержимого Setup. Установку для текущего пользователя проверяют отдельно на изолированной VM. См. [порядок приёмки](docs/release.md).

## Внешний проект

Передайте путь к распакованному SDK в `CMAKE_PREFIX_PATH`. Минимальный пример состоит из двух файлов.

```cmake
cmake_minimum_required(VERSION 3.25)
project(Reader VERSION 0.1.0 LANGUAGES CXX RC)
find_package(WinZero CONFIG REQUIRED COMPONENTS core settings)
winzero_add_app(Reader VERSION "0.1.0" HOT_SOURCES main.cpp MODULES settings)
```

```cpp
#include <winzero/winzero.h>

class Reader final : public wz::AppWindow {
    void OnPaint(wz::Canvas& c, wz::UiContext& ui) override {
        c.DrawTextUtf8("Ready", 24, 24, 240, 36, 20, ui.GetTheme().text);
    }
    void OnAfterFirstFrame() override { MarkReady(); }
};
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    Reader app;
    return app.Run(instance, {});
}
```

Пример поддерживает проверку кадра. Для замера второй фазы добавьте проверку результата пользовательского действия в `OnBenchAction`.

## Что измерено

| Файл Release x64 | Размер в байтах | Лимит в байтах |
|---|---:|---:|
| Minimal | 284 160 | 286 720 |
| Showcase со всеми пятью модулями | 515 584 | 532 480 |

Размеры относятся к неподписанному комплекту 1.0.0-rc.3. Для приёмки тёплого запуска Minimal на эталонном ПК требуются обе медианы — **до 60 мс от запуска процесса** и **до 30 мс от входа в `Run`**. Оба интервала заканчиваются после первого видимого кадра и `DwmFlush`. Цели оптимизации 45 / 16 мс и проверка относительного замедления сохранены. Замеры ПК и VM учитываются раздельно. На физическом ПК четыре серии RC3 по 30 тёплых стартов дали медианы **51,86–52,42 мс** от запуска и **25,62–26,30 мс** внутри процесса. Разброс p95, точная сборка и открытые проверки приведены в [отчёте RC3](docs/acceptance-1.0.0-rc.3.ru.md) и [сводке RC3](bench/baseline-v1.0.json). Для ARM64 подтверждена только компиляция. См. также [методику](bench/README.md).

Showcase при старте слушает только локальный интерфейс. Доступ из LAN включается отдельно. Обновления устанавливаются вручную. Перед использованием см. [ограничения](docs/limits.md).
