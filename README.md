<p align="center"><img src="assets/ai-notice.gif" alt="Внимание: использовалась нейросеть в разработке данного репозитория" width="760"></p>

# gm_turbostroi_x64

Чистая 64-битная реализация **Turbostroi** (`gmsv_turbostroi_win64.dll`) на **C++17 + LuaJIT** для **Garry's Mod (ветка `x86-64`)** и **Metrostroi Subway Simulator**.

## Особенности
- Поддержка **64-битного клиента (`gmod_win64`)** и **64-битного выделенного сервера (`srcds_win64`)**.
- Корректное завершение и `join` всех рабочих потоков в `GMOD_MODULE_CLOSE()` и `API_DeinitializeTrain()` через `std::shared_ptr` + `std::condition_variable` — **без крашей при `reload` и смене карты**.
- Многопоточная симуляция систем поездов (электрика, пневматика, БУВ/БУКП, АРС) на всех доступных ядрах процессора.

## Структура проекта
- `src/gmsv_turbostroi_win64.cpp` — основной GMod C++17 бинарный модуль и менеджер потоков
- `src/luajit_worker.cpp` — изолированный LuaJIT-воркер для потоков вагонов
- `src/turbostroi_shared.h` — общие структуры данных и синхронизация

## Установка (Windows x64)
1. Скопируйте `gmsv_turbostroi_win64.dll` в папку `garrysmod/lua/bin/`.
2. Убедитесь, что в `garrysmod/lua/bin/` также присутствует `gmsv_turbostroi_win32.dll` (скрипт проверки Metrostroi проверяет наличие этого имени файла перед вызовом `require("turbostroi")`, после чего 64-битный GMod/SRCDS загружает `gmsv_turbostroi_win64.dll`).
3. При запуске карты в консоли должно появиться:
   ```text
   Metrostroi: Clean C++17 Turbostroi x64 initialized (N CPU threads)!
   Metrostroi: Turbostroi DLL be loaded successfuly.
   Metrostroi: Simulation acceleration ENABLED!
   ```

## Оригинальный репозиторий
Проект является современной 64-битной C++17-переработкой оригинального модуля **Turbostroi** от автора Metrostroi (Black Phoenix):
- Оригинал (32-bit): https://github.com/PhoenixBlack/gm_turbostroi


