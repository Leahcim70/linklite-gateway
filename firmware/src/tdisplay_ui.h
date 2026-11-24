#pragma once
#ifdef ENABLE_TDISPLAY
#include "mesh_controller.h"
#include "button.h"
#include "display_idle.h"
#include <mutex>
#include <freertos/queue.h>

class TDisplayUi {
public:
    explicit TDisplayUi(MeshController &controller) : controller_(controller) {}
    void begin();
    void loop();
    void raw();
    void touch() { idle_.touch(millis()); }
    void noteConsole() { touch(); }
    uint32_t idleMs() const { return idle_.idleMs(millis()); }
    bool screenOn() const { return idle_.on(); }
    bool busy();
private:
    enum class Command { Refresh, Toggle, Next };
    struct State {
        int number = 0;  // 0 with `all` = all bands, 0 without = no band paired
        bool all = false, known = false, on = false, busy = false;
        String note = "Startet ...";
    };
    static void workerEntry(void *self);
    void worker();
    State one(const Light &light, Command command);
    State all(const std::vector<Light> &lights, Command command);
    void draw();
    MeshController &controller_;
    std::mutex mutex_;
    State state_;
    QueueHandle_t commands_ = nullptr;
    TaskHandle_t task_ = nullptr;
    bool started_ = false;
    DebouncedButton powerButton_, nextButton_;
    DisplayIdle idle_;
    uint32_t lastDraw_ = 0;
    String drawn_;
};
#endif
