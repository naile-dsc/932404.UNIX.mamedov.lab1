# Лабораторная работа №5: Имитатор `/dev/zero` (блочное устройство)

## Описание
Модуль ядра Linux, реализующий виртуальное блочное устройство `/dev/zero_blk0` с использованием подсистемы `blk-mq`.

Основные особенности:
* Режим работы: **синхронный**, **только для чтения** (`set_disk_ro(disk, 1)` и проверка `req_op(rq) != REQ_OP_READ` в `queue_rq`).
* При чтении каждый сегмент буфера запроса заполняется нулями (`bvec_kmap_local` + `memset` + `kunmap_local`).
* Виртуальный размер устройства по умолчанию — **64 MiB** (настраивается через параметр модуля `size_mb`).
* Реализована корректная выгрузка модуля и каскадная обработка ошибок инициализации.
* Совместимость с ядрами Linux 5.15+ и 6.9+ (включая 6.18).

## Структура репозитория
* `zero_blk.c` — исходный код модуля ядра.
* `Makefile` — сценарий сборки модуля.

## Сборка

### В обычном Linux (Ubuntu/Debian и др.)
Установите заголовки текущего ядра и инструменты сборки, затем выполните:
```bash
sudo apt install -y build-essential linux-headers-$(uname -r)
make
```

### В WSL2 (при отсутствии `Module.symvers`)
С указанием пути к подготовленным исходникам ядра `WSL2-Linux-Kernel`:
```bash
make KDIR=~/wsl-kernel KBUILD_MODPOST_WARN=1
```

## Загрузка и проверка

1. **Загрузка модуля:**
   ```bash
   sudo insmod zero_blk.ko
   dmesg | tail -n 5
   lsblk | grep zero_blk0
   ```
   Вывод:
   ```text
   zero_blk: loaded (/dev/zero_blk0, 64 MiB, read-only)
   zero_blk0 252:0    0    64M  1 disk
   ```

2. **Тест чтения (ожидаются только нули):**
   ```bash
   sudo dd if=/dev/zero_blk0 bs=4096 count=1 status=none | hexdump -C
   ```
   Вывод:
   ```text
   00000000  00 00 00 00 00 00 00 00  00 00 00 00 00 00 00 00  |................|
   *
   00001000
   ```

3. **Тест запрета записи:**
   ```bash
   echo "test" | sudo dd of=/dev/zero_blk0 bs=512 count=1
   ```
   Вывод:
   ```text
   dd: IO error: Permission denied
   ```

4. **Выгрузка модуля:**
   ```bash
   sudo rmmod zero_blk
   dmesg | tail -n 3
   ```
   Вывод:
   ```text
   zero_blk: unloaded
   ```