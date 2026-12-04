# Лабораторная работа №2: Конкурентный контейнер

Конкурентное управление файлами в разделяемом томе Docker с использованием POSIX Shell и блокировок `flock`.

## Состав репозитория
- `Dockerfile` — сборка минималистичного образа на базе `alpine:latest`.
- `script.sh` — скрипт на POSIX Shell (`#!/bin/sh`), атомарно создающий файлы `001`, `002`... под блокировкой `flock` и удаляющий их с задержкой в 1 секунду.

## Сборка и запуск

1. Собрать образ и создать разделяемый том:
   ```sh
   docker build -t lab2-worker .
   docker volume create lab2_shared
   ```

2. Запустить 1, 10 или 50 экземпляров контейнера:
   ```sh
   # 1 экземпляр:
   docker run -d --name worker_1 -v lab2_shared:/shared lab2-worker

   # 10 экземпляров:
   for i in $(seq 1 10); do docker run -d --name "worker_$i" -v lab2_shared:/shared lab2-worker; done

   # 50 экземпляров:
   for i in $(seq 1 50); do docker run -d --name "worker_$i" -v lab2_shared:/shared lab2-worker; done
   ```

3. Проверить содержимое общего тома:
   ```sh
   docker run --rm -v lab2_shared:/shared alpine sh -c "ls -la /shared && head -n 2 /shared/[0-9]*"
   ```

4. Остановить и удалить контейнеры:
   ```sh
   docker rm -f $(docker ps -aq --filter "ancestor=lab2-worker")
   ```