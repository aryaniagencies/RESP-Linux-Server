#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <charconv>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Server {
public:
    using Handler = std::function<std::string(std::string_view arg)>;

    explicit Server(uint16_t port) {
        fd_ = socket(AF_INET, SOCK_DGRAM, 0);
        sockaddr_in addr{.sin_family = AF_INET, .sin_port = htons(port), .sin_addr = {INADDR_ANY}};
        bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    }
    ~Server() { if (fd_ >= 0) close(fd_); }

    void on(std::string cmd, Handler fn) { handlers_[std::move(cmd)] = std::move(fn); }

    void run() {
        char buf[65507]; // max IPv4 UDP payload
        for (;;) {
            sockaddr_storage peer{};
            socklen_t len = sizeof(peer);
            ssize_t n = recvfrom(fd_, buf, sizeof(buf), 0, reinterpret_cast<sockaddr*>(&peer), &len);
            if (n <= 0) continue;

            std::string_view datagram(buf, static_cast<size_t>(n));
            std::string out;

            // 1-2: split every RESP array frame in this datagram
            while (!datagram.empty()) {
                auto frame = next_array_frame(datagram);
                if (frame.empty()) break;

                // 3-4: route to host app handler
                auto it = handlers_.find(std::string(frame[0]));
                std::string reply = (it != handlers_.end())
                    ? it->second(frame.size() > 1 ? frame[1] : std::string_view{})
                    : "-ERR unknown cmd\r\n";

                // 5: repack as RESP bulk string and append to reply datagram
                out += "$" + std::to_string(reply.size()) + "\r\n" + reply + "\r\n";
            }

            if (!out.empty()) {
                sendto(fd_, out.data(), out.size(), 0, reinterpret_cast<sockaddr*>(&peer), len);
            }
        }
    }

private:
    int fd_ = -1;
    std::unordered_map<std::string, Handler> handlers_;

    static bool read_line(std::string_view& s, std::string_view& line) {
        auto pos = s.find("\r\n");
        if (pos == std::string_view::npos) return false;
        line = s.substr(0, pos);
        s.remove_prefix(pos + 2);
        return true;
    }

    static std::vector<std::string_view> next_array_frame(std::string_view& s) {
        std::vector<std::string_view> parts;
        std::string_view hdr;
        if (!read_line(s, hdr) || hdr.empty() || hdr[0] != '*') return {};

        size_t count = 0;
        std::from_chars(hdr.data() + 1, hdr.data() + hdr.size(), count);
        parts.reserve(count);

        for (size_t i = 0; i < count; ++i) {
            std::string_view bulk_hdr, val;
            if (!read_line(s, bulk_hdr) || bulk_hdr.empty() || bulk_hdr[0] != '$') return {};
            size_t bytes = 0;
            std::from_chars(bulk_hdr.data() + 1, bulk_hdr.data() + bulk_hdr.size(), bytes);
            if (s.size() < bytes + 2) return {};
            val = s.substr(0, bytes);
            s.remove_prefix(bytes + 2);
            parts.push_back(val);
        }
        return parts;
    }
};

