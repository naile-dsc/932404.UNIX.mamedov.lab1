#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr std::uint16_t kPort = 8080;
constexpr int kListenBacklog = 16;
constexpr std::size_t kBufferSize = 4096;

volatile sig_atomic_t g_was_sighup = 0;
volatile sig_atomic_t g_stop_requested = 0;

void signal_handler(int signal_number) {
    if (signal_number == SIGHUP) {
        g_was_sighup = 1;
    } else if (signal_number == SIGINT) {
        g_stop_requested = 1;
    }
}

class TcpServer {
public:
    TcpServer() = default;
    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    ~TcpServer() {
        cleanup();
    }

    bool init(std::uint16_t port) {
        if (!setup_signals()) {
            return false;
        }
        if (!setup_socket(port)) {
            return false;
        }
        return true;
    }

    bool run() {
        std::cout << "Сервер запущен на порту " << port_
                  << " (PID: " << getpid() << ")" << std::endl;

        while (!g_stop_requested) {
            fd_set read_fds;
            FD_ZERO(&read_fds);
            FD_SET(server_fd_, &read_fds);

            int max_fd = server_fd_;
            if (client_fd_ != -1) {
                FD_SET(client_fd_, &read_fds);
                if (client_fd_ > max_fd) {
                    max_fd = client_fd_;
                }
            }

            const int ready = pselect(max_fd + 1, &read_fds, nullptr, nullptr,
                                      nullptr, &wait_mask_);

            if (ready == -1 && errno != EINTR) {
                std::perror("pselect");
                return false;
            }

            if (g_was_sighup) {
                g_was_sighup = 0;
                std::cout << "Получен сигнал SIGHUP" << std::endl;
            }

            if (g_stop_requested) {
                break;
            }

            if (ready <= 0) {
                continue;
            }

            const bool server_ready = FD_ISSET(server_fd_, &read_fds) != 0;
            const bool client_ready =
                (client_fd_ != -1) && (FD_ISSET(client_fd_, &read_fds) != 0);

            if (server_ready) {
                handle_new_connection();
            }

            if (client_ready) {
                handle_client_data();
            }
        }

        std::cout << "Завершение работы сервера" << std::endl;
        return true;
    }

private:
    int server_fd_ = -1;
    int client_fd_ = -1;
    std::uint16_t port_ = 0;
    sigset_t original_mask_{};
    sigset_t wait_mask_{};
    bool mask_saved_ = false;

    bool setup_signals() {
        sigset_t blocked_mask;
        sigemptyset(&blocked_mask);
        sigaddset(&blocked_mask, SIGHUP);
        sigaddset(&blocked_mask, SIGINT);

        if (sigprocmask(SIG_BLOCK, &blocked_mask, &original_mask_) == -1) {
            std::perror("sigprocmask");
            return false;
        }
        mask_saved_ = true;

        wait_mask_ = original_mask_;
        sigdelset(&wait_mask_, SIGHUP);
        sigdelset(&wait_mask_, SIGINT);

        struct sigaction action {};
        action.sa_handler = signal_handler;
        sigemptyset(&action.sa_mask);
        action.sa_flags = 0;

        if (sigaction(SIGHUP, &action, nullptr) == -1 ||
            sigaction(SIGINT, &action, nullptr) == -1) {
            std::perror("sigaction");
            return false;
        }

        return true;
    }

    bool setup_socket(std::uint16_t port) {
        port_ = port;

        server_fd_ = socket(AF_INET, SOCK_STREAM, 0);
        if (server_fd_ == -1) {
            std::perror("socket");
            return false;
        }

        if (server_fd_ >= FD_SETSIZE) {
            std::cerr << "Дескриптор серверного сокета превышает FD_SETSIZE\n";
            return false;
        }

        int reuse = 1;
        if (setsockopt(server_fd_, SOL_SOCKET, SO_REUSEADDR,
                       &reuse, sizeof(reuse)) == -1) {
            std::perror("setsockopt");
            return false;
        }

        sockaddr_in address {};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        address.sin_port = htons(port_);

        if (bind(server_fd_, reinterpret_cast<sockaddr*>(&address),
                 sizeof(address)) == -1) {
            std::perror("bind");
            return false;
        }

        if (listen(server_fd_, kListenBacklog) == -1) {
            std::perror("listen");
            return false;
        }

        return true;
    }

    void handle_new_connection() {
        const int new_fd = accept(server_fd_, nullptr, nullptr);
        if (new_fd == -1) {
            std::perror("accept");
            return;
        }

        std::cout << "Новое подключение (fd=" << new_fd << ")" << std::endl;

        if (new_fd >= FD_SETSIZE) {
            close(new_fd);
            std::cerr << "Подключение закрыто: дескриптор >= FD_SETSIZE" << std::endl;
            return;
        }

        if (client_fd_ == -1) {
            client_fd_ = new_fd;
            std::cout << "Соединение оставлено открытым" << std::endl;
        } else {
            close(new_fd);
            std::cout << "Лишнее соединение закрыто" << std::endl;
        }
    }

    void handle_client_data() {
        char buffer[kBufferSize];
        const ssize_t received = recv(client_fd_, buffer, sizeof(buffer), 0);

        if (received > 0) {
            std::cout << "Получено байт: " << received << std::endl;
        } else if (received == 0) {
            std::cout << "Клиент закрыл соединение" << std::endl;
            close_fd(client_fd_);
        } else {
            std::perror("recv");
            close_fd(client_fd_);
        }
    }

    static void close_fd(int& fd) {
        if (fd != -1) {
            close(fd);
            fd = -1;
        }
    }

    void cleanup() {
        close_fd(client_fd_);
        close_fd(server_fd_);
        if (mask_saved_) {
            sigprocmask(SIG_SETMASK, &original_mask_, nullptr);
            mask_saved_ = false;
        }
    }
};

}  // namespace

int main() {
    TcpServer server;
    if (!server.init(kPort)) {
        return EXIT_FAILURE;
    }
    return server.run() ? EXIT_SUCCESS : EXIT_FAILURE;
}
