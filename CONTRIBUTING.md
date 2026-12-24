# Contributing / Как помочь проекту

Спасибо за интерес к **gm_turbostroi_x64**! Любые исправления, оптимизации и баг-репорты приветствуются.

---

## Сборка из исходников (Windows x64)

Понадобится `g++` (MinGW-w64 / MSYS2) и установленный **Garry's Mod (64-bit)** (для линковки с `lua_shared.dll`):

```bash
g++ -shared -std=c++17 -O3 -DNDEBUG -DGMOD_ALLOW_DEPRECATED \
  -o gmsv_turbostroi_win64.dll \
  src/gmsv_turbostroi_win64.cpp src/luajit_worker.cpp \
  "C:/Program Files (x86)/Steam/steamapps/common/GarrysMod/bin/win64/lua_shared.dll" \
  -Wl,--enable-auto-import
```

## Как проверить изменения

1. Скопируйте собранный `gmsv_turbostroi_win64.dll` в `garrysmod/lua/bin/`.
2. Убедитесь, что рядом лежит пустой `gmsv_turbostroi_win32.dll` (нужен для проверки загрузки в Metrostroi).
3. Запустите карту с Metrostroi и убедитесь, что в консоли есть `Simulation acceleration ENABLED!`, а `reload` / смена карты проходят без вылетов.

## Pull Requests

1. Сделайте форк репозитория и создайте ветку под свои изменения.
2. Держите правки сфокусированными на одной задаче (один фикс / одна оптимизация = один PR).
3. В описании PR кратко напишите, что изменено и как вы это проверили.
