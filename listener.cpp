#include <cstdint>
#include <cstdio>
#include <iostream>
#include <print>
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <memory>

#include <boost/asio/io_context.hpp>
#include <sdbusplus/asio/connection.hpp>
#include <sdbusplus/asio/object_server.hpp>
#include <sdbusplus/bus/match.hpp>
#include <sdbusplus/message.hpp>

// 可能會從 PropertiesChanged 訊號中收到的資料型態集合。
using PropertyVariant = std::variant<bool, int64_t, uint64_t, double, std::string>;
using PropertyMap = std::map<std::string, PropertyVariant>;

int main()
{
    // 使用 boost::asio 的 io_context 作為統一事件迴圈。
    boost::asio::io_context io;

    // 建立與 system bus 的非同步連線，並綁定到同一個 io_context。
    auto conn = std::make_shared<sdbusplus::asio::connection>(io);

    // 註冊 listener 自己的 D-Bus 名稱，避免其他程式搶用。
    conn->request_name("xyz.openbmc_project.my_heartbeat.listener");

    // 用來儲存當前的警報閾值，預設為 200.0。使用 shared_ptr 方便在多個 callback 中捕捉。
    auto currentThreshold = std::make_shared<double>(200.0);

    // 讓 Listener 本身也成為一個 D-Bus Server，對外開放設定介面
    sdbusplus::asio::object_server objectServer(conn);
    
    std::shared_ptr<sdbusplus::asio::dbus_interface> configIface =
        objectServer.add_interface("/xyz/openbmc_project/my_listener/config", "xyz.openbmc_project.Listener.Config");

    // 註冊 AlarmThreshold，並自訂 setter/getter，讓外部修改 D-Bus 屬性時，自動更新我們的 currentThreshold
    configIface->register_property(
        "AlarmThreshold",
        *currentThreshold,
        [currentThreshold](const double& newVal, double& oldVal) {
            *currentThreshold = newVal;
            oldVal = newVal; // 更新 D-Bus 內部暫存的值
            std::println("🔔 警報閾值已被外部透過 D-Bus 更改為: {}", *currentThreshold);
            return 1; // 回傳 1 表示數值有變動，sdbusplus 會自動對外發送 PropertiesChanged 訊號
        },
        [currentThreshold](const double& /* oldVal */) {
            return *currentThreshold;
        });

    configIface->initialize();

    // match rule 設計：
    // 1. type='signal'：只接收訊號。
    // 2. interface='org.freedesktop.DBus.Properties'：只接收 PropertiesChanged 訊號。
    // 使用 sdbusplus 內建的 match::rules 來產生，減少手動字串拼貼錯誤與維護成本
    const std::string matchRule =
        sdbusplus::bus::match::rules::propertiesChanged(
            "/xyz/openbmc_project/sensors/fan_tach/my_heartbeat",
            "xyz.openbmc_project.Sensor.Value");

    sdbusplus::bus::match::match propertiesChanged(
        *conn,
        matchRule,
        [currentThreshold](sdbusplus::message::message& msg) {
            std::string interfaceName;
            PropertyMap changedProperties;
            std::vector<std::string> invalidatedProperties;

            // 防禦性解包：避免因訊息結構異常而 crash。
            try
            {
                msg.read(interfaceName, changedProperties, invalidatedProperties);
            }
            catch (const std::exception& e)
            {
                std::println(stderr, "解析 PropertiesChanged 訊號失敗: {}", e.what());
                return;
            }

            // 再次確認 interface，增加防護層。
            if (interfaceName != "xyz.openbmc_project.Sensor.Value")
            {
                return;
            }

            auto it = changedProperties.find("Value");
            if (it == changedProperties.end())
            {
                std::println("PropertiesChanged 訊號中未包含 Value 屬性，已忽略。");
                return;
            }

            const PropertyVariant& prop = it->second;
            double value = 0.0;
            bool valid = false;

            if (const double* d = std::get_if<double>(&prop))
            {
                value = *d;
                valid = true;
            }
            else if (const int64_t* i = std::get_if<int64_t>(&prop))
            {
                value = static_cast<double>(*i);
                valid = true;
            }
            else if (const uint64_t* u = std::get_if<uint64_t>(&prop))
            {
                value = static_cast<double>(*u);
                valid = true;
            }
            else if (const std::string* s = std::get_if<std::string>(&prop))
            {
                try
                {
                    value = std::stod(*s);
                    valid = true;
                }
                catch (const std::exception&)
                {
                    std::println(stderr, "Value 屬性為字串，但無法轉換為數值: {}", *s);
                }
            }

            if (!valid)
            {
                std::println(stderr, "Value 屬性型態不受支援，已忽略。");
                return;
            }

            std::println("收到 Value = {}", value);
            if (value > *currentThreshold)
            {
                std::println("🚨 [嚴重警報] 數值超過閾值 {}，啟動最高轉速散熱！", *currentThreshold);
            }
        });

    // 啟動同一個 event loop，禁止使用 while / timer polling。
    io.run();

    return 0;
}
