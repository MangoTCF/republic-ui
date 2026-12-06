# Republic UI

Republic UI заменяет интерфейс Workers & Resources: Soviet Republic на рендерер Dear ImGui поверх Direct3D 11. Плагин работает через TesmioLoader на 64-битной Steam-версии игры 1.2.0.9.

[English README](README.md) · [API для модов](MODDING-API.md) · [Мастерская Steam](https://steamcommunity.com/sharedfiles/filedetails/?id=3851990205&l=russian) · [GitHub](https://github.com/MangoTCF/republic-ui)

## Что заменено

- Главное меню, списки сохранений и карт, настройка новой республики, параметры, кампании, обучение, титры и категории Мастерской
- Верхняя панель ресурсов и времени, боковое меню, строительная панель, панель быстрых инструментов, уведомления и инструменты карты
- Окна зданий и транспорта, настройки логистики и распределительных офисов, инструмент назначения строительных контор, приборы воды, канализации, отопления и отходов, диалоги исследований
- Экономика, население, торговля, маршруты, списки транспорта, а также панели редактора ландшафта и редактора зданий

Сочетание Ctrl+Shift+U в любой момент переключает интерфейс между Republic UI и стандартным интерфейсом игры.

## Совместимость с модами

Republic UI предоставляет C-ABI сервис `"wrsr.republic.ui"` версии `1`. Другие плагины TesmioLoader могут добавлять кнопки на панель здания, вкладки инспектора, окна поверх мира, пункты бокового меню и страницы главного меню без перехвата Direct3D 11 и правки памяти игры. Подробности описаны в [MODDING-API.md](MODDING-API.md).

Плагин работает вместе с Panel Foundry, Housing Exchange, The Republic Ledger, Republic Search, Stockroom, Efficient Logistics, Roadworks Traffic и MoveNode.

## Установка

Нужны 64-битная Steam-версия игры 1.2.0.9 и [TesmioLoader 0.4.6](https://steamcommunity.com/sharedfiles/filedetails/?id=3773169177).

1. Подпишитесь на TesmioLoader и Republic UI в Мастерской Steam или скопируйте `republic_ui.dll` в `tesmioloader/plugins/`.
2. Откройте TesmioLauncher и включите `republic_ui`.
3. Запустите игру через TesmioLauncher.

## Сборка из исходников

Нужны MinGW-w64 (`x86_64-w64-mingw32-g++`) и GNU Make. Исходники Dear ImGui v1.93.1 и `tesmio_api.h` уже включены в репозиторий.

```bash
./build.sh
```

Готовый файл появляется в `build/republic_ui.dll`. Скрипт `./package.sh` собирает пакет для Мастерской Steam в `build/workshop/republic-ui/`.

## Лицензия

GNU General Public License v3.0, см. [LICENSE](LICENSE). Исходники Dear ImGui распространяются по лицензии MIT ([imgui/LICENSE.txt](imgui/LICENSE.txt)).
