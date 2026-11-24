#pragma once
#ifdef ENABLE_GATEWAY
#include "gateway_server.h"
#include <Preferences.h>
#include <mutex>
#include "mesh_controller.h"

class Gateway {
public:
    explicit Gateway(MeshController &controller) : controller_(controller) {}
    void begin();
    void loop();
    void status();
    void access();
    void setupAp();
    bool closeSetup();
    bool configure(const String &json, String &error);
    bool setPassword(const String &password);
private:
    enum class Operation { Scan, Pair, Configure, Remove };
    bool authorize(bool write = false);
    void reply(int code, const String &json);
    void error(int code, const char *message);
    void control(bool color);
    void registerRoutes();
    void sendInfo();
    void sendLights();
    void sendState();
    TickType_t controllerWait();
    void startJob(Operation operation);
    void sendJob();
    static void workerEntry(void *self);
    void worker();
    MeshController &controller_;
    GatewayServer server_;
    Preferences prefs_;
    String password_, apName_;
    bool ready_ = false, ap_ = false, connected_ = false;
    uint32_t connectedAt_ = 0;
    std::mutex jobMutex_;
    TaskHandle_t workerTask_ = nullptr;
    bool jobRunning_ = false;
    uint32_t jobId_ = 0;
    Operation jobOperation_ = Operation::Scan;
    int jobLight_ = 0;
    FoundDevice jobDevice_;
    std::vector<FoundDevice> candidates_;
    String jobJson_ = "{\"id\":0,\"state\":\"idle\"}";
};
#endif
