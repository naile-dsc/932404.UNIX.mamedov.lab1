#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <new>
#include <string>
#include <thread>

// 1. Класс события (передаётся только по указателю, копирование запрещено)
class Event {
private:
    int id;
    std::string payload;

public:
    Event(int eventId, const std::string& text)
        : id(eventId), payload(text) {
    }

    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;

    int getId() const { return id; }
    const std::string& getPayload() const { return payload; }
};

// 2. Монитор: данные + флаг готовности + мьютекс + условная переменная
class Monitor {
private:
    std::mutex mtx;
    std::condition_variable cv;
    bool ready = false;
    bool stopping = false;
    Event* data = nullptr;

public:
    Monitor() = default;

    ~Monitor() {
        delete data;
    }

    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;

    // Отправка события (вызывает поставщик)
    bool provide(Event* event) {
        if (event == nullptr) {
            return false;
        }

        std::unique_lock<std::mutex> lock(mtx);

        // Ждём, пока потребитель не заберёт предыдущее событие
        // (внутри cv.wait встроен цикл while для защиты от ложных пробуждений)
        cv.wait(lock, [this]() { return !ready || stopping; });

        if (stopping) {
            return false;
        }

        data = event;
        ready = true;

        std::cout << "[Поставщик]   Отправлено событие #" << event->getId()
            << " (\"" << event->getPayload() << "\", адрес: " << event << ")"
            << std::endl;

        cv.notify_one();
        return true;
    }

    // Получение события (вызывает потребитель)
    Event* consume() {
        std::unique_lock<std::mutex> lock(mtx);

        // Спим с нагрузкой ~0% на ЦП, пока не появится событие или сигнал остановки
        cv.wait(lock, [this]() { return ready || stopping; });

        if (!ready) {
            return nullptr;
        }

        Event* event = data;
        data = nullptr;
        ready = false;

        std::cout << "[Потребитель] Получено событие   #" << event->getId()
            << " (\"" << event->getPayload() << "\", адрес: " << event << ")"
            << std::endl;

        cv.notify_one();
        return event;
    }

    // Завершение работы монитора
    void stop() {
        std::unique_lock<std::mutex> lock(mtx);
        stopping = true;
        cv.notify_all();
    }
};

// 3. Поток-поставщик
class Producer {
private:
    Monitor& monitor;
    int eventsCount;

public:
    Producer(Monitor& mon, int count) : monitor(mon), eventsCount(count) {}

    void run() {
        for (int i = 1; i <= eventsCount; ++i) {
            std::this_thread::sleep_for(std::chrono::seconds(1));

            Event* event = new (std::nothrow) Event(i, "Задача #" + std::to_string(i));
            if (event == nullptr) {
                std::cerr << "Ошибка выделения памяти" << std::endl;
                break;
            }

            if (!monitor.provide(event)) {
                delete event;
                break;
            }
        }

        monitor.stop();
    }
};

// 4. Поток-потребитель
class Consumer {
private:
    Monitor& monitor;

public:
    explicit Consumer(Monitor& mon) : monitor(mon) {}

    void run() {
        while (true) {
            Event* event = monitor.consume();
            if (event == nullptr) {
                break;
            }
            delete event;
        }
    }
};

int main() {
    setlocale(LC_ALL, "Russian");
    const int TOTAL_EVENTS = 5;

    Monitor monitor;
    Producer producer(monitor, TOTAL_EVENTS);
    Consumer consumer(monitor);

    std::thread consumerThread(&Consumer::run, &consumer);
    std::thread producerThread(&Producer::run, &producer);

    producerThread.join();
    consumerThread.join();

    std::cout << "Все события обработаны, программа завершена." << std::endl;
    return 0;
}