#include "remote.hpp"

#include "uc_tables.h"

namespace m4 {

namespace {

const uc_param& centre() {
    return *std::find_if(uc_params, uc_params + uc_n_params,
                         [](const uc_param& p) { return std::strcmp(p.name, "centre_mm") == 0; });
}

// The gateway's and the modules' reasons as sentences.
std::string sentence(const std::string& reason) {
    static const std::map<std::string, std::string> SENTENCES = {
        {"control_held", "The dashboard has control. Release it there first."},
        {"replay_mode", "This is a recording. It cannot be steered."},
        {"infeasible", "The ball cannot go there."},
        {"out_of_range", "The ball cannot go there."},
        {"wrong_state", "Not possible at the moment."},
        {"no_ack", "No answer from the rig."},
        {"module_address_unknown", "The rig is not connected."},
    };
    const auto found = SENTENCES.find(reason);
    return found == SENTENCES.end() ? "Refused: " + reason : found->second;
}

}  // namespace

double Remote::lowest() {
    return centre().min;
}
double Remote::highest() {
    return centre().max;
}

void Remote::receive(const std::string& text) {
    try {
        const Json frame(text);
        const JsonNode root = frame.root();
        const std::string kind = root["ws"].text_or("");
        if (kind == "hello") {
            *this = Remote();
            client_ = root["client"].whole();
            if (const JsonNode height = root["params"]["centre_mm"]; !height.is_null())
                confirmed_ = height.number();
            wanted_ = confirmed_.value_or(START_MM);
        } else if (kind == "control") {
            control_changed(root["controller"]);
        } else if (kind == "error") {
            const std::string reason = root["reason"].text();
            if (reason != "not_controller")  // says the same as "control_held"
                note_ = sentence(reason);
            if (reason == "control_held") {
                if (!asked_)
                    note_ = "Not done: the dashboard has control.";
                asked_ = false;
            }
        } else if (kind == "cmd_state") {
            answered(root);
        }
    } catch (const Error&) {
        // Not a frame of the contract: the gateway has newer ones that this app does not know.
    }
}

void Remote::lost() {
    asked_ = steers_ = false;
    client_ = -1;
}

void Remote::steer(bool on, const View& view) {
    note_.clear();
    if (!on) {
        leaving_.push_back(R"({"ws":"control","action":"release"})");
        asked_ = steers_ = false;
        return;
    }
    if (view.game()) {
        note_ = "The rig is in game mode: the player moves the ball.";
        return;
    }
    begin_at_.reset();
    const auto target = view.status ? view.status->target : std::nullopt;
    needs_hold_ = !view.status || view.status->mode != "hold";
    if (view.status && view.status->mode != "hold")
        begin_at_ = target;
    wanted_ = confirmed_.value_or(target.value_or(START_MM));
    asked_ = true;
    leaving_.push_back(R"({"ws":"control","action":"take"})");
}

void Remote::control_changed(const JsonNode& controller) {
    const bool mine = !controller.is_null() && controller.whole() == client_;
    if (!mine && steers_)
        note_ = "The control went back to the dashboard.";
    if (!mine)
        steers_ = false;
    if (!mine || !asked_)
        return;
    asked_ = false;
    steers_ = true;
    if (needs_hold_) {
        send_command(R"("cmd":"mode","mode":"hold")");
        hold_request_ = requests_;
    }
    if (begin_at_)
        move_to(*begin_at_);
}

void Remote::move_to(double height) {
    note_.clear();
    wanted_ = std::round(std::clamp(height, lowest(), highest()));
    send_command(format(R"("cmd":"set","param":"centre_mm","value":%.0f)", wanted_));
}

void Remote::press(const std::string& cmd) {
    note_.clear();
    asked_ = false;
    if (!steers_)
        leaving_.push_back(R"({"ws":"control","action":"take"})");
    send_command(R"("cmd":")" + cmd + "\"");
    if (!steers_)
        leaving_.push_back(R"({"ws":"control","action":"release"})");
}

void Remote::send_command(const std::string& fields) {
    leaving_.push_back(format(R"({"ws":"cmd","client_req":%lld,%s})", ++requests_, fields.c_str()));
}

// Everybody sees the answers to everybody's commands; only a refusal to one client alone has no
// "client".
void Remote::answered(const JsonNode& frame) {
    const std::string state = frame["state"].text();
    const bool mine = frame["client"].is_null() || frame["client"].whole() == client_;
    const bool is_height = frame["param"].text_or("") == "centre_mm";
    if (state == "pending")
        return;
    if (is_height && !frame["applied"].is_null())
        confirmed_ = frame["applied"].number();
    const std::string reason = frame["reason"].text_or("");
    const bool flying_board_keeps_mode = frame["cmd"].text_or("") == "mode" &&
                                         frame["client_req"].whole() == hold_request_ &&
                                         reason == "wrong_state";
    if (mine && state != "confirmed" && reason != "not_controller" && !flying_board_keeps_mode)
        note_ = sentence(reason);
    // An answer to an earlier move must not pull the slider back from the latest one.
    if (is_height && confirmed_ && (!mine || frame["client_req"].whole() == requests_))
        wanted_ = *confirmed_;
}

}  // namespace m4
