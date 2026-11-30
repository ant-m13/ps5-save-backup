# Implementation roadmap / Фактический статус

ТЗ прочитано полностью 2026-11-30. Исходный репозиторий пустой. Это **альфа-итерация**, не
завершение всех критериев стабильной версии. Ни одна физическая PS5 не тестировалась.

IMPLEMENTED = код есть; HOST VERIFIED = проверено на синтетических Linux-данных;
PS5 BUILT = скомпилировано, не запущено; HARDWARE NOT RUN = аппаратных доказательств нет;
LIMITED = реализована только указанная часть; NOT IMPLEMENTED = отсутствует.

| Этап / требование | Реализация | Проверки / ограничения |
|---|---|---|
| Исследование исходников, лицензий, сборки и дизайна | IMPLEMENTED | research.md; без копирования Garlic; GPLv3+ с учётом SDK |
| SDK/deps, хеши, встроенные CA/UI, parser overlays | IMPLEMENTED / PS5 BUILT | SDK 0.50, PacBrew 0.41.1, libarchive 3.8.11, libxml2 2.15.4; 15 source archives проверены |
| Single instance до состояния, закрытие/порт | IMPLEMENTED / HOST VERIFIED / PS5 BUILT | Linux duplicate/kill/restart; PS5 fcntl HARDWARE NOT RUN |
| Конфигурация, SQLite, постоянная очередь | IMPLEMENTED / HOST VERIFIED | частные файлы, DELETE/FULL, 64 активных задания; PS5 NOT RUN |
| Read-only inventory PS5 | LIMITED / PS5 BUILT | observed savedata_prospero layout; metadata/name/PSN details incomplete |
| Нативный безопасный снимок / game exclusion | NOT IMPLEMENTED | capability false; реальные PS5 операции заблокированы |
| Decrypt / Encrypt / Resign / PFS / registration | NOT IMPLEMENTED | ABI не угадывается; нужны независимая реализация и физические проверки |
| ZIP/ZIP64, SHA-256, согласованные представления | IMPLEMENTED / HOST VERIFIED / PS5 BUILT | оба представления пока synthetic-v1; near-limit/PS5 large-file NOT RUN |
| Local / USB identity / публикация | IMPLEMENTED / HOST VERIFIED / PS5 BUILT | Local + USB mock, marker, no-overwrite; native USB/exFAT NOT RUN |
| FTP / FTPS / SMB2/3 / HTTPS DAV / Yandex REST | IMPLEMENTED / HOST VERIFIED / PS5 BUILT | настоящие адаптеры, synthetic servers, Samba signing+encryption; real cloud/Windows/NAS/PS5 NOT RUN |
| Индекс из хранилища без старой БД | IMPLEMENTED / HOST VERIFIED | SHA-256 и actual ZIP/manifest; encrypted needs password |
| Pin, локальная ротация, запрет сетевой автоочистки | IMPLEMENTED / HOST VERIFIED | durable events; ownership/pin/newer-good-version checks; сомнительное время не повод удалять |
| Delivery plans, partial, cancel/retry | IMPLEMENTED / HOST VERIFIED | staging сохраняется для недоставленных данных; orphan reconciliation частично ручной |
| Startup / interval / pause | IMPLEMENTED / HOST VERIFIED | монотонные интервалы; только после настройки |
| Daily/DST/provider overrides/game-close/resume | NOT IMPLEMENTED | watcher не заменяется одной задержкой |
| Verify / AES-256-GCM | IMPLEMENTED / HOST VERIFIED / PS5 BUILT | bounded streaming, wrong password/tamper/truncation; PS5 KDF benchmark NOT RUN |
| Fixture restore / safety / journal / recovery | IMPLEMENTED / HOST VERIFIED | same/missing/other synthetic profile, safety и old_moved rollback; не Sony registration |
| Нативный restore / перенос профилей/приставок | NOT IMPLEMENTED | fail-closed; физические/in-game сценарии NOT RUN |
| Garlic detection/import | NOT IMPLEMENTED | формат исследован; неизвестный ZIP не считается восстановимым |
| UI три раздела / RU-EN / темы / мастер / защита | IMPLEMENTED / HOST VERIFIED | 23 Playwright tests, 20 screenshot configurations, partial manual review |
| Полный advanced UI | LIMITED | дополнительные batch/profile/override/import flows pending; редактирование подключения через API |
| Обычный экспорт / import preview-confirm | IMPLEMENTED / HOST VERIFIED | секреты/чужие Local/USB пути не переносятся, автоматика выключена |
| Защищённый config export/import с секретами | NOT IMPLEMENTED | архивный AEAD есть, configuration envelope/API/UI ещё не подключены |
| Системные уведомления / файл логов | LIMITED | безопасный stderr fallback; нативные уведомления и ротация/экспорт файла pending |
| Проверка/скачивание обновления без запуска | IMPLEMENTED / PS5 BUILT | origins/checksum/ELF; real release download NOT RUN; подпись pending |
| CI / gated releases / corresponding sources | IMPLEMENTED | выполнение Actions фиксируется отдельно; stable gate false; теги не создавались |
| Hardware one-console / external two-console | HARDWARE NOT RUN | чек-листы и Issue template; двухконсольная совместимость экспериментальна |

## До стабильной версии

1. Независимый нативный адаптер: обязательный набор контейнера/метаданных, безопасный снимок,
   подтверждённый ABI и исключение запуска игры во время изменения.
2. PFS, защищённые метаданные, регистрация, журнал/компенсация Sony-side изменений и страховочная
   копия. Не разблокировать до аппаратной приёмки на тестовых сохранениях.
3. Garlic fixtures/import, защищённые настройки, advanced UI/расписания, notifications/logs,
   дополнительные негативные/ресурсные/fuzz-сценарии.
4. Одна PS5 с двумя тестовыми профилями: original/decrypted, исходный/другой профиль, отсутствующий
   слот, Resign/PFS/registration и загрузка игрой, архивы без исходной БД/конфигурации.
5. Реальные протоколы PS5/Windows/NAS/Яндекс, rest mode, нагрузка/размеры/KDF.
6. Внешняя проверка двух приставок отдельной категорией; отсутствие второй не мешает alpha.

## Последние локальные результаты

- Unit: 94 assertions; ASan/UBSan с leak detection passed (синтетические данные).
- Service/protocol suite: 16 tests, 15 passed + 1 explicit Yandex skip в обычной host binary.
- Instrumented network suite: все 6 сценариев passed, включая explicit FTPS и создание корня Яндекса.
- Playwright: 23 passed, 20 screenshot variants; i18n dictionaries checked.
- PS5: ELF64 AMD64 с modern parser overlays собран; физический запуск NOT RUN.
- Все 15 corresponding-source архивов скачаны и SHA-256 проверен.

Числа обновляются после финального общего прогона. Успех GitHub Actions не выводится из
локальной сборки; его результат фиксируется отдельно. Стабильный релиз и теги не создаются.

Первый Actions run `46375388190`: PS5 job passed; host compiler/unit/integration/security/sanitizers
passed; Playwright 21/23 — переполнение RU 360 px на Linux. Исправление responsive navigation
и более подробная диагностика включены в следующий прогон. Локальная проверка не заменяет его.

Повторный Actions run `46405791645` на commit `729e65c07cdf51b8224ec08add37815c1beb884c`:
host и PS5 jobs **SUCCESS**, включая 23 Playwright-теста на Linux. Это результат именно
этого commit, не проверка следующих локальных изменений и не аппаратная приёмка.

2026-11-30 владелец подтвердил временное отсутствие доступа к PS5. По запросу подготовлены
подробный русский `docs/hardware-testing.md` и `docs/hardware-test-report-template.md`:
первый безопасный сеанс A–C, отложенные архивные D и нативные E проверки, отдельная
двухконсольная категория F. Все аппаратные результаты **NOT RUN**, native этап **BLOCKED**
до реализации и доказательства защит. hardware-acceptance.json не изменялся.
