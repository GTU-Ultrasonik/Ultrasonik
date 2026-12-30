// Phone mode bridge: stands in for M3's Wi-Fi side on the rig, where M3 (esp32_rig) only has USB.
//   phone app -> M5 gateway -> M4 trajectory -> target_points -> this program -> "hedef <cm>" -> M3
//   M3's text log -> this program -> status -> gateway (the app shows the ball) and M4 (learns the address)
// Stop on the phone stops the flight. Start is refused: the motor starts only with the BOOT button on M3.
// M2's program and the recording use the same port, so M3's text is read from the recording, not from the port.
// Build: g++ -std=c++17 -O2 -Wall -o phone_bridge phone_bridge.cpp    Run: ./phone_bridge /dev/ttyUSB0 LOGFILE
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>

namespace {

constexpr int BOARD_PORT = 5005, M4_PORT = 5006, GATEWAY_PORT = 5010;  // shared/contract/protocol.md
constexpr int LOWEST_CM = 15, HIGHEST_CM = 80;                         // what M3 accepts
constexpr double STATUS_S = 1.0 / 30, REPEAT_S = 2.0, SILENT_S = 5.0;

double now_s() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

// The value behind "key": in one of the contract's flat messages; from: where to start looking.
std::optional<std::string> field(const std::string& json, const std::string& key, size_t from = 0) {
    size_t at = json.find("\"" + key + "\"", from);
    if (at == std::string::npos || (at = json.find(':', at)) == std::string::npos)
        return {};
    at = json.find_first_not_of(" \t", at + 1);
    if (at == std::string::npos)
        return {};
    if (json[at] == '"') {
        const size_t end = json.find('"', at + 1);
        return end == std::string::npos ? std::nullopt : std::optional(json.substr(at + 1, end - at - 1));
    }
    return json.substr(at, json.find_first_of(",}] ", at) - at);
}

// What M3 says about itself in its text log.
struct Board {
    std::string state = "fault", fault = "power_up";
    std::optional<double> height_mm, target_mm;
    double throttle = 0;  // contract's rpm field on this rig: (us - 1000) * 20
    double heard_s = -1e9;

    void read(const std::string& line) {
        double t, us_wanted, us, us_hover;
        int target, height;
        char state_text[16];
        if (std::sscanf(line.c_str(), "%lf,%d,%d,%lf,%lf,%lf", &t, &target, &height, &us_wanted, &us, &us_hover) == 6) {
            target_mm = target;
            height_mm = height;
            throttle = std::max(0.0, (us - 1000) * 20);
        } else if (line.find("KAMERA:") != std::string::npos) {
            const size_t top = line.find(" top "), m3 = line.find("| M3: ");
            const size_t cm = line.find(", top ");
            if (top == std::string::npos || m3 == std::string::npos || cm == std::string::npos)
                return;
            height_mm = std::atof(line.c_str() + cm + 6) * 10;
            target_mm.reset();
            throttle = 0;
            if (std::sscanf(line.c_str() + m3, "| M3: %15[a-z]", state_text) == 1)
                set(state_text);
        } else if (line.find("KALKIS") != std::string::npos) {
            set("launch");
        } else if (line.find("TOP KALKTI") != std::string::npos) {
            set("run");
        } else if (line.find("UCUS DURDU") != std::string::npos) {
            set("fault");
        } else if (line.find("DURDU") != std::string::npos) {
            set("idle");
        } else {
            return;
        }
        heard_s = now_s();
    }

    void set(const std::string& name) {
        if (name != "idle" && name != "launch" && name != "run" && name != "fault")
            return;
        state = name;
        fault = name == "fault" ? "power_up" : "none";
    }
};

int udp_socket(int port) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // only programs on this computer
    if (s < 0 || bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) < 0) {
        std::perror("UDP 5005 (another bridge running?)");
        std::exit(1);
    }
    return s;
}

void send_to(int s, int port, const std::string& text) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<uint16_t>(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sendto(s, text.data(), text.size(), 0, reinterpret_cast<sockaddr*>(&a), sizeof a);  // nobody there: the next one
}

// The line break in front ends whatever M3 has read from the height frames.
void to_board(int port, const std::string& command) {
    const std::string line = "\n" + command + "\n";
    if (write(port, line.data(), line.size()) != static_cast<ssize_t>(line.size())) {
        std::perror("M3");
        std::exit(1);
    }
}

std::string number_or_null(const std::optional<double>& x) {
    return x ? std::to_string(std::lround(*x)) : "null";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "phone_bridge PORT LOGFILE\n");
        return 2;
    }
    const int board = open(argv[1], O_WRONLY | O_NOCTTY);
    if (board < 0) {
        std::perror(argv[1]);
        return 1;
    }
    const int log = open(argv[2], O_RDONLY);
    if (log < 0) {
        std::perror(argv[2]);
        return 1;
    }
    const int s = udp_socket(BOARD_PORT);
    const double begin = now_s();
    const auto session = static_cast<unsigned>(std::chrono::system_clock::now().time_since_epoch().count() / 1000 % 4000000000LL);
    const std::string head = "\"src\":\"m3\",\"session\":" + std::to_string(session) + ",\"t\":";
    const auto ms = [&] { return std::to_string(static_cast<long long>((now_s() - begin) * 1000)); };

    Board m3;
    std::string line, mode = "hold";
    int sent_cm = -1, wanted_cm = -1;
    double sent_s = -1e9, status_s = 0;
    std::printf("Telefon koprusu hazir: %s\n", argv[1]);
    std::fflush(stdout);

    for (;;) {
        pollfd p{s, POLLIN, 0};
        poll(&p, 1, 10);
        char buffer[4096];
        ssize_t n;
        while ((n = recv(s, buffer, sizeof buffer, MSG_DONTWAIT)) > 0) {
            const std::string json(buffer, static_cast<size_t>(n));
            const std::string type = field(json, "type").value_or("");
            if (type == "target_points") {
                const size_t last = json.rfind("\"h\"");  // 200 ms ahead: makes up for a part of the delay
                if (last == std::string::npos)
                    continue;
                const double mm = std::atof(field(json, "h", last).value_or("nan").c_str());
                if (mm >= 0 && mm <= 1000)
                    wanted_cm = std::clamp(static_cast<int>(std::lround(mm / 10)), LOWEST_CM, HIGHEST_CM);
            } else if (type == "command") {
                const std::string cmd = field(json, "cmd").value_or(""), id = field(json, "request_id").value_or("");
                const std::string wanted_mode = field(json, "mode").value_or("");
                if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos)
                    continue;
                bool ok = false;
                if (cmd == "stop") {
                    to_board(board, "dur");
                    ok = true;
                } else if (cmd == "mode" && (wanted_mode == "hold" || wanted_mode == "wave")) {
                    mode = wanted_mode;
                    ok = true;
                }
                std::printf("telefon: %s %s%s\n", cmd.c_str(), wanted_mode.c_str(), ok ? "" : " (yapilmadi)");
                std::fflush(stdout);
                send_to(s, GATEWAY_PORT, "{\"type\":\"ack\"," + head + ms() + ",\"request_id\":" + id + ",\"cmd\":\"" + cmd +
                                             "\",\"ok\":" + (ok ? "true" : "false") + ",\"pending\":false,\"reason\":\"" +
                                             (ok ? "ok" : "wrong_state") + "\"}");
            }
        }

        while ((n = read(log, buffer, sizeof buffer)) > 0)
            for (ssize_t i = 0; i < n; i++) {
                if (buffer[i] == '\n') {
                    m3.read(line);
                    line.clear();
                } else if (line.size() < 400) {
                    line += buffer[i];
                }
            }

        const double now = now_s();
        // sent again now and then: M3 may have restarted, or noise may have spoiled a line
        if (wanted_cm > 0 && (wanted_cm != sent_cm || now - sent_s > REPEAT_S)) {
            to_board(board, "hedef " + std::to_string(wanted_cm));
            if (wanted_cm != sent_cm) {
                std::printf("telefon -> hedef %d cm\n", wanted_cm);
                std::fflush(stdout);
            }
            sent_cm = wanted_cm;
            sent_s = now;
        }
        if (now - status_s >= STATUS_S && now - m3.heard_s < SILENT_S) {  // M3 silent: the gateway shows it as gone
            status_s = now;
            const std::string status =
                "{\"type\":\"status\"," + head + ms() + ",\"state\":\"" + m3.state + "\",\"fault\":\"" + m3.fault +
                "\",\"mode\":\"" + mode + "\",\"target_valid\":" + (m3.target_mm ? "true" : "false") +
                ",\"target_mm\":" + number_or_null(m3.target_mm) + ",\"h_used_mm\":" + number_or_null(m3.height_mm) +
                ",\"n_wanted_rpm\":null,\"rpm\":" + std::to_string(std::lround(m3.throttle)) +
                ",\"bottom_power_pm\":0,\"top_power_pm\":0}";
            send_to(s, GATEWAY_PORT, status);
            send_to(s, M4_PORT, status);
        }
    }
}
