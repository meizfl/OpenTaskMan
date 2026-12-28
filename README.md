# OpenTaskMan

Переносимая сборка использует C++20 для интерфейса, C11 для системных модулей, CMake, SDL 3.2+ и Cairo 1.18+. SDL управляет окном, событиями и запуском программ. Cairo рисует интерфейс. Данные о процессах и ресурсах поступают из `/proc` на Linux, из libproc и Mach на macOS и из системных API на Windows.

На BSD доступны Services, Networking и список процессов. Applications использует X11.
Для сборки нужны пакеты SDL3, Cairo, XCB, pkg-config, CMake и компилятор C++20.
Управление процессами на BSD поддерживает завершение и изменение nice с проверкой времени запуска.

## Сборка

На Linux установите пакеты разработки SDL3, Cairo, XCB и Wayland, а также `wayland-scanner`, компиляторы C и C++20 и CMake 3.20 или новее. На macOS можно установить зависимости через Homebrew (`brew install cmake sdl3 cairo pkgconf`). Выполните из корня проекта:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/taskmgr
```

На macOS после сборки откройте `build/taskmgr.app` командой `open build/taskmgr.app`.


Чтобы собрать macOS-приложение со статическими зависимостями, установите инструменты сборки `cmake`, `ninja`, `meson` и `pkgconf`. Скрипт соберёт SDL3, Cairo, Pixman, libpng и zlib из закреплённых исходников.

```sh
scripts/build-macos-static-deps.sh "$PWD/build-macos-deps"
cmake -S . -B build-macos -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_OSX_DEPLOYMENT_TARGET=13.0 \
  -DOPENTASKMAN_MACOS_STATIC_PREFIX="$PWD/build-macos-deps"
cmake --build build-macos
open build-macos/taskmgr.app
```

На Windows пример для Visual Studio и vcpkg с динамическими библиотеками. Укажите путь к установленному vcpkg в переменной `VCPKG_ROOT`:

```powershell
& "$env:VCPKG_ROOT/vcpkg.exe" install sdl3:x64-windows cairo:x64-windows
cmake -S . -B build -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
.\build\Release\taskmgr.exe
```

## Готовые сборки x86-64

- Windows: распакуйте `dist/taskmgr-windows-x86_64.zip` и запустите `taskmgr.exe` из папки с DLL.
- Linux: запустите `dist/linux-x86_64/taskmgr`. Бинарник динамический и использует системные glibc (2.34+), libstdc++ с поддержкой `GLIBCXX_3.4.35`, SDL3, Cairo, XCB и Wayland.

Интерфейс переносимой версии воспроизводит классическую компоновку Wine Task Manager. Элементы и подписи могут отличаться в зависимости от доступных системных данных и шрифтов.

Для **Edit Debug Channels** в Linux-сборке нужен Wine из `PATH`. CMake встраивает помощник в ELF, если при сборке доступен `x86_64-w64-mingw32-g++`.

**Help → Contents** открывает встроенное руководство на английском. Исходный текст доступен в [OpenTaskMan User Guide](docs/user-guide.md).

## Возможности

Список процессов по умолчанию обновляется раз в секунду. Интервал задаётся в меню **View**. Заголовки столбцов меняют сортировку. F5 обновляет список вручную. Выбранный процесс можно завершить с подтверждением. На Linux и macOS отправляется SIGTERM. На Windows используется TerminateProcess. Кнопка **Run program** открывает отдельное окно для запуска программы или открытия файла, папки и URL. Вкладка **Performance** показывает историю CPU и памяти, графики логических CPU и занятый объём swap/pagefile по доступным данным. Подробности в [Performance](docs/performance.md).

Загрузка CPU в таблице измеряется относительно одного логического ядра и может превышать 100%. Прочерк означает, что значение недоступно или ещё не получено. Просмотр и завершение процессов зависят от прав пользователя.

Исходники Wine и `Makefile.in` сохранены для прежней сборки. Приоритет и завершение процессов, классические меню и функциональность трея описаны в [Process control](docs/process-control.md).

Фоновый опрос не блокирует отрисовку. Вкладка **Networking** показывает сетевые интерфейсы, скорости RX/TX, суммарный трафик и IP-адреса выбранного интерфейса. На Windows сетевые данные поступают из IP Helper, на macOS — из системной таблицы интерфейсов. Вкладка **Users** показывает доступные ОС записи о сессиях.

На вкладке **Applications** показаны окна с заголовками. **Switch To** активирует выбранное окно, а **End Task** отправляет ему обычный запрос на закрытие. На Linux поддерживаются Plasma Wayland и оконные менеджеры с EWMH в X11. В других Wayland-сессиях могут быть доступны только окна XWayland. На macOS список содержит приложения из AppKit, поэтому **End Task** запрашивает завершение приложения целиком.

## Быстрая проверка на Linux

```sh
SDL_VIDEODRIVER=dummy SDL_RENDER_DRIVER=software ./build/taskmgr --smoke-test
```

Проверка получает два снимка процессов и рисует четыре вкладки без видимого окна.

## Тесты и документация

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Для тестов CMake использует установленный Catch2 3.8.1 или загружает этот выпуск с проверкой контрольной суммы. Если установлен Doxygen, команда `cmake --build build --target api_docs` генерирует справку API. Разделение слоёв, формат кадра и результаты замера описаны в [архитектуре Foundation](docs/architecture.md).

Модели, ошибки, возможности и контракты провайдеров описаны в [Core contracts](docs/core-contracts.md). Источники данных Linux, ограничения и команды проверки приведены в [Linux backend](docs/linux-backend.md).

Поток опроса и вкладка Networking описаны в [GUI foundation](docs/gui-foundation.md).

Порядок упаковки, матрица проверок и ограничения релиза приведены в [Release checklist](docs/release.md).
