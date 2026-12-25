// The camera delay (T2.1): how old the scene in a picture is when the program gets the picture.
//
// An LED is switched at known times and the camera watches it. A picture shows the LED half as
// bright as usual when it was switched in the middle of that picture's exposure, so the first
// picture past half brightness comes between `delay` and `delay + one period` after the switching.
// The LED is switched at evenly spread moments between two pictures; the mean of these times minus
// half a period is the delay. Switching on and off are averaged, so an LED that is too bright for
// the camera (it crosses half brightness early going on and late going off) does not change the
// result.
//
// The camera reads its rows one after the other, so the LED must be where the tube is.
#pragma once
#include "capture.hpp"
#include "platform.hpp"

namespace m2 {

class LedBoard {  // firmware/led_delay on a spare ESP32
public:
    explicit LedBoard(const std::string& port);  // throws Error when the board does not answer
    double set(bool on);                         // when the LED switched, on now_s()
    double slowest_answer_s() const { return slowest_; }

private:
    std::string ask(char c, char wanted, double timeout_s);
    SerialPort serial_;
    double slowest_ = 0;
};

struct DelayResult {
    std::vector<double> delays_ms;  // one per repetition
    double mean_ms = NaN, largest_deviation_ms = NaN;
    double period_ms = NaN;
    cv::Point led;        // where it was found in the picture
    double contrast = 0;  // on minus off, grey levels
    int missed = 0;       // switchings that no picture showed
};

// `set_led` switches the LED and returns the time at which it switched. Throws Error when no
// blinking LED is found. `progress` is called after every repetition.
DelayResult measure_delay(Source& camera, const std::function<double(bool)>& set_led,
                          int repetitions, int phases,
                          const std::function<void(int, double)>& progress = {});

}  // namespace m2
