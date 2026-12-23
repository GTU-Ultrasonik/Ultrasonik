// Stand-ins that play M2's partners in a second terminal.
#include <cstdio>

#include "tools.hpp"
#include "ultrasonik_contract.h"

namespace m2 {

int receive_udp(int port, double seconds) {
    UdpSocket socket("0.0.0.0", port);
    std::printf("listening on UDP port %d, Ctrl+C stops\n", port);
    std::string data;
    int heights = 0, bad = 0;
    const double start = now_s();
    while (!interrupted && (seconds <= 0 || now_s() - start < seconds)) {
        if (!socket.receive(data, 0.2))
            continue;
        const std::string problems = contract_problems(data);
        if (!problems.empty()) {
            ++bad;
            std::printf("NOT A CONTRACT MESSAGE (%s): %s\n", problems.c_str(), data.c_str());
        } else if (data.find("\"height\"") == std::string::npos || ++heights % 30 == 1) {
            std::printf("%s\n", data.c_str());  // heights come 60 times a second: every 30th
        }
        std::fflush(stdout);
    }
    std::printf("%d heights, %d bad messages\n", heights, bad);
    return bad ? 1 : 0;
}

int receive_serial(const std::string& port, int baud, double seconds) {
    SerialPort serial(port, baud);
    std::printf("reading %s, Ctrl+C stops\n", port.c_str());
    uc_decoder_t decoder;
    uc_decoder_init(&decoder);
    uc_seq_track_t track{};
    int frames = 0, old = 0;
    const double start = now_s();
    while (!interrupted && (seconds <= 0 || now_s() - start < seconds)) {
        for (const char byte : serial.read(0.1)) {
            uc_frame_t f;
            for (bool ready = uc_decoder_feed(&decoder, static_cast<uint8_t>(byte), &f); ready;
                 ready = uc_decoder_poll(&decoder, &f)) {
                uc_height_t h;
                if (f.type != UC_HEIGHT || !uc_unpack_height(f.payload, f.len, &h))
                    continue;
                if (uc_seq_accept(&track, f.session, f.seq) == UC_SEQ_OLD) {
                    ++old;
                    continue;
                }
                if (++frames % 30 == 1)
                    std::printf(
                        "frame %u  raw %d%s  filtered %d%s%s  %d mm/s  %.1f fps\n", h.frame_no,
                        h.raw_mm, h.flags & UC_HFLAG_RAW_VALID ? "" : " (invalid)", h.filt_mm,
                        h.flags & UC_HFLAG_FILT_VALID ? "" : " (invalid)",
                        h.flags & UC_HFLAG_BRIDGED ? " bridged" : "", h.vel_mm_s, h.fps_x10 / 10.0);
            }
        }
        std::fflush(stdout);
    }
    std::printf("%d heights, %u CRC errors, %d old or repeated\n", frames, decoder.crc_errors, old);
    return 0;
}

int send_command(const std::string& param, double value, int port) {
    UdpSocket socket;
    const uint32_t session = random_session();
    const std::string text = param == "recalibrate"
                                 ? format(
                                       "{\"type\":\"command\",\"src\":\"m5\",\"session\":%u,\"t\":"
                                       "0,\"request_id\":1,\"cmd\":\"recalibrate\"}",
                                       session)
                                 : write_set(session, 0, 1, param, value, "m5");
    const double start = now_s();
    socket.send(text, "127.0.0.1", port);
    std::string ack;
    if (!socket.receive(ack, 1)) {
        std::printf("no answer on port %d: is `m2 run` running?\n", port);
        return 1;
    }
    std::printf("%s\n(after %.1f ms)\n", ack.c_str(), (now_s() - start) * 1000);
    return ack.find("\"ok\":true") == std::string::npos ? 1 : 0;
}

}  // namespace m2
