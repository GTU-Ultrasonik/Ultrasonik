// Steering the ball from the phone: what the app asks the gateway, and what it makes of the
// answers. The app is one more browser for the gateway (contract, section 5): it takes control, and
// from then on its commands are accepted and the dashboard only watches. No network and no drawing
// here.
#pragma once
#include <utility>

#include "rig.hpp"

namespace m4 {

class Remote {
public:
    static constexpr double START_MM = 500;

    // One frame of the gateway's WebSocket.
    void receive(const std::string& frame);
    // The connection ended: the gateway has taken the control back.
    void lost();
    // The frames to send since the last call.
    std::vector<std::string> take() { return std::exchange(leaving_, {}); }

    // The switch. The ball stays where it is: a wave ends and settles at the height it has now.
    void steer(bool on, const View& view);
    bool steers() const { return steers_; }
    // The slider was let go at this height (mm).
    void move_to(double height);
    // "start", "stop" or "reset". Without the switch, control is taken for this one command.
    void press(const std::string& cmd);

    // The height the ball was last sent to (mm).
    double wanted() const { return wanted_; }
    // What the user has to know, e.g. why a command was refused; "" when all is well.
    const std::string& note() const { return note_; }

    static double lowest();  // the range of the contract (mm)
    static double highest();

private:
    void send_command(const std::string& fields);
    void control_changed(const JsonNode& controller);
    void answered(const JsonNode& frame);

    std::vector<std::string> leaving_;
    long long client_ = -1;  // the number the gateway gave to this app
    long long requests_ = 0;
    bool asked_ = false, steers_ = false;
    std::optional<double> begin_at_;  // where the ball stays when the steering begins
    // Steering asks for hold mode only when the rig is in another one, and a board that is flying
    // refuses a mode change: that refusal is no reason for a note, M4 holds all the same.
    bool needs_hold_ = false;
    long long hold_request_ = -1;
    std::optional<double>
        confirmed_;  // unknown while nobody has set a height since the gateway's start
    double wanted_ = START_MM;
    std::string note_;
};

}  // namespace m4
