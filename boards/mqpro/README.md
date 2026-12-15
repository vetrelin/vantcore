# Первый запуск Vantcore на MangoPi MQ-Pro

Экспериментальный порт для Allwinner D1. Проверка на физической плате ещё нужна.

## Подготовка

В корне проекта выполните `mingw32-make mqpro` в Windows или `make mqpro` в Linux. Файл `vantcore-mqpro.Image` содержит заголовок [RISC-V Image](https://docs.kernel.org/arch/riscv/boot-image-header.html) и ядро. Его нужно скопировать как обычный файл на доступный U-Boot раздел. Запись поверх всей карты уничтожит существующую разметку.

Нужна уже загружающаяся плата с OpenSBI, U-Boot в S-mode, командой [booti](https://docs.u-boot.org/en/latest/usage/cmd/booti.html) и работающей консолью UART0. Ядро использует текущие настройки порта. Понадобится DTB именно от MQ-Pro из рабочей системы. HDMI пока не используется.

## Пробная загрузка

Прервите автозагрузку в консоли U-Boot и проверьте окружение.

```text
version
help booti
bdinfo
printenv kernel_addr_r fdt_addr_r
mmc list
ls mmc 0:1 /
```

Пример ниже предполагает, что карта видна как `mmc 0:1` и оба файла лежат в корне раздела. Замените номер устройства, раздел и пути по фактическому выводу. Адреса kernel_addr_r и fdt_addr_r должны быть заданы, указывать на свободные непересекающиеся области RAM, а DTB должен находиться вне диапазона ядра 0x40200000–0x4020a07f. При несовпадении карты памяти или ошибке любой команды остановитесь.

```text
load mmc 0:1 ${kernel_addr_r} /vantcore-mqpro.Image
load mmc 0:1 ${fdt_addr_r} /sun20i-d1-mangopi-mq-pro.dtb
booti ${kernel_addr_r} - ${fdt_addr_r}
```

U-Boot должен разместить ядро на 2 МиБ выше начала RAM (0x40000000). Ядро ожидает номер потока 0 в a0 и указатель на DTB в a1. Для таймера используется частота 24 МГц, для UART0 — адрес 0x02500000 и шаг регистров 4 байта.

Успешный запуск начинается со строки `Vantcore 0.6 | RV64 | MangoPi MQ-Pro`. Примерно через секунду после `Breakpoint resumed` ожидаются `Timer: 100 ticks`, `Physical pages: OK`, `Sv39: translation OK`, `U-mode: OK`, `Disk: unavailable` и `vantcore>`. Драйвер microSD ядра ещё не реализован. U-Boot читает карту только на этапе загрузки. Введите `fetch` и проверьте объём RAM. Сохраните журнал от OpenSBI до последней строки. Для возврата к обычной системе перезагрузите плату. Команды выше не меняют сохранённое окружение U-Boot.
