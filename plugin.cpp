#include "OpenRGBPluginInterface.h"
#include <QBluetoothAddress>
#include <QBluetoothDeviceInfo>
#include <QBluetoothDeviceDiscoveryAgent>
#include <QLowEnergyController>
#include <QLowEnergyService>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <QVBoxLayout>
#include <QMetaObject>
#include <QRegularExpression>
#include <QTimer>
#include <QProcess>
#include <QCoreApplication>
#include <QSlider>
#include <QSettings>
#include <QEventLoop>
#include <cstdio>
#include <memory>
#include <algorithm>
#include <cmath>

class ElkPlugin final : public QObject, public OpenRGBPluginInterface
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID OpenRGBPluginInterface_IID FILE "plugin.json")
    Q_INTERFACES(OpenRGBPluginInterface)

public:
    explicit ElkPlugin(bool second_device = false) : second_device(second_device) {}
    OpenRGBPluginInfo GetPluginInfo() override
    {
        OpenRGBPluginInfo info{};
        info.Name = "ELK-BLEDOM / MELK";
        info.Description = "Two Bluetooth LE RGB strip controllers";
        info.Version = "0.4.1";
        info.Location = OPENRGB_PLUGIN_LOCATION_SETTINGS;
        info.Label = "ELK/MELK";
        return info;
    }
    unsigned int GetPluginAPIVersion() override { return OPENRGB_PLUGIN_API_VERSION; }
    void Load(OpenRGBPluginAPIInterface* api_ptr) override
    {
        api = api_ptr;
        widget = new QWidget;
        auto* layout = new QVBoxLayout(widget);
        address = new QLineEdit(widget);
        QSettings settings("OpenRGB", "ELK-MELK-Plugin");
        address->setText(settings.value(second_device ? "rightMac" : "leftMac").toString());
        address->setPlaceholderText(second_device ? "Right strip Bluetooth MAC" : "Left strip Bluetooth MAC");
        status = new QLabel(second_device ? "Strip 2" : "Strip 1", widget);
        auto* button = new QPushButton("Connect", widget);
        auto* onButton = new QPushButton("Turn on", widget);
        auto* offButton = new QPushButton("Turn off", widget);
        layout->addWidget(address);
        layout->addWidget(button);
        layout->addWidget(onButton);
        layout->addWidget(offButton);
        layout->addWidget(status);
        connect(button, &QPushButton::clicked, this, [this] { connectDevice(); });
        connect(onButton, &QPushButton::clicked, this, [this] {
            writePacket(QByteArray::fromHex("7e0404f00001ff00ef"));
        });
        connect(offButton, &QPushButton::clicked, this, [this] {
            writePacket(QByteArray::fromHex("7e0404000000ff00ef"));
        });
        if(!second_device)
        {
            second = new ElkPlugin(true);
            second->Load(api);
            layout->addWidget(second->GetWidget());
            vuButton = new QPushButton("Stereo VU meter: on", widget);
            audioStatus = new QLabel("PC audio: starting", widget);
            brightnessLabel = new QLabel("Minimum VU brightness: 25%", widget);
            brightnessSlider = new QSlider(Qt::Horizontal, widget);
            brightnessSlider->setRange(10, 90);
            brightnessSlider->setValue(25);
            layout->addWidget(vuButton);
            layout->addWidget(audioStatus);
            layout->addWidget(brightnessLabel);
            layout->addWidget(brightnessSlider);
            connect(brightnessSlider, &QSlider::valueChanged, this, [this](int value) {
                brightnessFloor = value / 100.0;
                brightnessLabel->setText(QString("Minimum VU brightness: %1%").arg(value));
            });
            connect(vuButton, &QPushButton::clicked, this, [this] {
                vuEnabled = !vuEnabled;
                vuButton->setText(vuEnabled ? "Stereo VU meter: on" : "Stereo VU meter: off");
                if(vuEnabled) startAudio();
                else
                {
                    stopAudio();
                    if(rgb) { rgb->SetZoneColor(0, 0, ToRGBColor(0x08, 0x8F, 0xA8)); writeColor(); }
                    if(second && second->rgb)
                    {
                        second->rgb->SetZoneColor(0, 0, ToRGBColor(0xFF, 0x65, 0x00));
                        second->writeColor();
                    }
                }
            });
        }
        // A client process must not open another BLE connection to devices owned by the server.
        if(!QCoreApplication::arguments().contains("--client"))
        {
            connectDevice();
            if(!second_device) startAudio();
        }
    }
    QWidget* GetWidget() override { return widget; }
    QMenu* GetTrayMenu() override { return nullptr; }
    void Unload() override
    {
        if(!second_device)
        {
            writePacket(QByteArray::fromHex("7e0404000000ff00ef"));
            if(second) second->writePacket(QByteArray::fromHex("7e0404000000ff00ef"));
            QEventLoop waitForBle;
            QTimer::singleShot(400, &waitForBle, &QEventLoop::quit);
            waitForBle.exec();
        }
        if(!second_device) stopAudio();
        if(second) { second->Unload(); delete second; second = nullptr; }
        if(api && rgb) api->UnregisterVirtualRGBControllerInThread(rgb);
        rgb = nullptr;
        if(scanner) scanner->stop();
        if(controller) controller->disconnectFromDevice();
        if(scanner) scanner->stop();
        service.reset();
        controller.reset();
        delete widget;
        widget = nullptr;
    }
    void OnProfileAboutToLoad() override {}
    void OnProfileLoad(nlohmann::json) override {}
    nlohmann::json OnProfileSave() override { return nullptr; }
    unsigned char* OnSDKCommand(unsigned int, unsigned char*, unsigned int*) override { return nullptr; }
    void ProfileManagerUpdated(unsigned int) override {}
    void ResourceManagerUpdated(unsigned int) override {}
    void SettingsManagerUpdated(unsigned int) override {}

private:
    void connectDevice()
    {
        const QString mac = address->text().trimmed().toUpper();
        if(mac.isEmpty())
        {
            status->setText("Enter the strip Bluetooth address");
            return;
        }
        if(!QRegularExpression("^([0-9A-F]{2}:){5}[0-9A-F]{2}$").match(mac).hasMatch())
        {
            status->setText("Invalid Bluetooth address");
            return;
        }
        QSettings settings("OpenRGB", "ELK-MELK-Plugin");
        settings.setValue(second_device ? "rightMac" : "leftMac", mac);
        if(controller) controller->disconnectFromDevice();
        service.reset();
        if(!scanner)
        {
            scanner = new QBluetoothDeviceDiscoveryAgent(this);
            auto foundMatch = [this](const QBluetoothDeviceInfo& found) {
                if(found.address().toString().compare(address->text().trimmed(), Qt::CaseInsensitive) != 0) return;
                scanner->stop();
                startController(found);
            };
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered, this, foundMatch);
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::deviceUpdated, this,
                    [foundMatch](const QBluetoothDeviceInfo& found, QBluetoothDeviceInfo::Fields) { foundMatch(found); });
            connect(scanner, &QBluetoothDeviceDiscoveryAgent::finished, this, [this] {
                if(!controller) QTimer::singleShot(2000, this, [this] { if(!controller) connectDevice(); });
            });
        }
        status->setText("Scanning Bluetooth...");
        scanner->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
    }
    void startController(const QBluetoothDeviceInfo& device)
    {
        controller.reset(QLowEnergyController::createCentral(device, this));
        status->setText("Connecting...");
        connect(controller.get(), &QLowEnergyController::connected, this, [this] {
            status->setText("Discovering BLE service...");
            controller->discoverServices();
        });
        connect(controller.get(), &QLowEnergyController::disconnected, this, [this] {
            status->setText("Disconnected");
        });
        connect(controller.get(), &QLowEnergyController::errorOccurred,
                this, [this](QLowEnergyController::Error) {
            status->setText("Bluetooth error, retrying...");
            QTimer::singleShot(3000, this, [this] { if(!rgb) connectDevice(); });
        });
        connect(controller.get(), &QLowEnergyController::discoveryFinished, this, [this] {
            // Both pairs are used by ELK-BLEDOM revisions.
            for(const char* id : {"0000fff0-0000-1000-8000-00805f9b34fb",
                                  "0000ffe5-0000-1000-8000-00805f9b34fb"})
            {
                const QBluetoothUuid uuid{QString(id)};
                if(controller->services().contains(uuid))
                {
                    service.reset(controller->createServiceObject(uuid, this));
                    break;
                }
            }
            if(!service) { status->setText("ELK-BLEDOM service not found"); return; }
            connect(service.get(), &QLowEnergyService::stateChanged, this,
                    [this](QLowEnergyService::ServiceState state) {
                if(state != QLowEnergyService::RemoteServiceDiscovered) return;
                for(const char* id : {"0000fff3-0000-1000-8000-00805f9b34fb",
                                      "0000ffe9-0000-1000-8000-00805f9b34fb"})
                {
                    characteristic = service->characteristic(QBluetoothUuid(QString(id)));
                    if(characteristic.isValid()) break;
                }
                if(!characteristic.isValid()) { status->setText("Write characteristic not found"); return; }
                if(!rgb) registerDevice();
                writePacket(QByteArray::fromHex("7e0404f00001ff00ef"));
                QTimer::singleShot(150, this, [this] {
                    if(second_device) writeVU(0.0, ToRGBColor(0xFF, 0x65, 0x00));
                    else writeVU(0.0, ToRGBColor(0x08, 0x8F, 0xA8));
                });
                status->setText("Connected: " + address->text());
            });
            service->discoverDetails();
        });
        controller->connectToDevice();
    }

    void registerDevice()
    {
        RGBController_Setup setup{};
        setup.name = second_device ? "MELK-OA10 Right" : "MELK-OA10 Left";
        setup.vendor = "ELK";
        setup.description = "Bluetooth LE RGB strip";
        setup.location = address->text().toStdString();
        setup.serial = setup.location;
        setup.type = DEVICE_TYPE_LEDSTRIP;
        setup.active_mode = 0;
        mode staticMode;
        staticMode.name = "Static";
        staticMode.color_mode = MODE_COLORS_PER_LED;
        staticMode.flags = MODE_FLAG_HAS_BRIGHTNESS;
        staticMode.brightness_min = 0;
        staticMode.brightness_max = 100;
        staticMode.brightness = 100;
        setup.modes.push_back(staticMode);
        zone strip;
        strip.name = "Strip";
        strip.type = ZONE_TYPE_LINEAR;
        strip.leds_count = strip.leds_min = strip.leds_max = 1;
        setup.zones.push_back(strip);
        led wholeStrip;
        wholeStrip.name = "Whole strip";
        setup.leds.push_back(wholeStrip);
        setup.object_ptr = this;
        setup.DeviceUpdateLEDs = [](void* ptr) { static_cast<ElkPlugin*>(ptr)->queueColor(); };
        setup.DeviceUpdateSingleLED = [](void* ptr, int) { static_cast<ElkPlugin*>(ptr)->queueColor(); };
        setup.DeviceUpdateZoneLEDs = [](void* ptr, int) { static_cast<ElkPlugin*>(ptr)->queueColor(); };
        setup.DeviceUpdateMode = [](void* ptr) { static_cast<ElkPlugin*>(ptr)->queueMode(); };
        rgb = api->CreateVirtualRGBController(&setup);
        api->RegisterVirtualRGBControllerInThread(rgb);
    }

    void queueColor()
    {
        // OpenRGB can call from another thread; BLE objects stay on the Qt UI thread.
        QMetaObject::invokeMethod(this, [this] { writeColor(); }, Qt::QueuedConnection);
    }
    void queueMode()
    {
        QMetaObject::invokeMethod(this, [this] {
            if(!rgb) return;
            QByteArray data = QByteArray::fromHex("7e070100ffffff00ef");
            data[3] = static_cast<char>(rgb->GetModeBrightness(0));
            writePacket(data);
            writeColor();
        }, Qt::QueuedConnection);
    }
    void writePacket(const QByteArray& data)
    {
        if(!service || !characteristic.isValid() ||
           service->state() != QLowEnergyService::RemoteServiceDiscovered) return;
        service->writeCharacteristic(characteristic, data, QLowEnergyService::WriteWithoutResponse);
    }
    void writeColor()
    {
        if(!rgb || !service || !characteristic.isValid() ||
           service->state() != QLowEnergyService::RemoteServiceDiscovered) return;
        const RGBColor color = rgb->GetZoneColor(0, 0);
        const QByteArray packet = QByteArray::fromHex("7e07050300000010ef");
        QByteArray data = packet;
        data[4] = static_cast<char>(RGBGetRValue(color));
        data[5] = static_cast<char>(RGBGetGValue(color));
        data[6] = static_cast<char>(RGBGetBValue(color));
        std::fprintf(stderr, "MELK write color %s %s\n", address->text().toUtf8().constData(),
                     data.toHex().constData());
        writePacket(data);
    }

    void writeVU(double level, RGBColor base)
    {
        if(!rgb || !service || service->state() != QLowEnergyService::RemoteServiceDiscovered) return;
        const double scale = brightnessFloor + (1.0 - brightnessFloor) * std::clamp(level, 0.0, 1.0);
        const unsigned int red = static_cast<unsigned int>(RGBGetRValue(base) * scale);
        const unsigned int green = static_cast<unsigned int>(RGBGetGValue(base) * scale);
        const unsigned int blue = static_cast<unsigned int>(RGBGetBValue(base) * scale);
        rgb->SetZoneColor(0, 0, ToRGBColor(red, green, blue));
        QByteArray packet = QByteArray::fromHex("7e07050300000020ef");
        packet[4] = static_cast<char>(red);
        packet[5] = static_cast<char>(green);
        packet[6] = static_cast<char>(blue);
        writePacket(packet);
    }

    void startAudio()
    {
        if(second_device || audio) return;
        audio = new QProcess(this);
        audio->setProcessChannelMode(QProcess::SeparateChannels);
        connect(audio, &QProcess::readyReadStandardOutput, this, [this] { consumeAudio(); });
        connect(audio, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
            if(audioStatus) audioStatus->setText("PC audio: capture unavailable");
        });
        audio->start("parec", {"--device=@DEFAULT_MONITOR@", "--raw", "--format=s16le",
                                "--rate=16000", "--channels=2", "--latency-msec=100"});
        vuTimer = new QTimer(this);
        vuTimer->setInterval(100);
        connect(vuTimer, &QTimer::timeout, this, [this] { updateVU(); });
        vuTimer->start();
        if(audioStatus) audioStatus->setText("PC audio: default output monitor");
    }
    void stopAudio()
    {
        if(vuTimer) { vuTimer->stop(); delete vuTimer; vuTimer = nullptr; }
        if(audio)
        {
            audio->terminate();
            if(!audio->waitForFinished(1500)) audio->kill();
            delete audio;
            audio = nullptr;
        }
        pcm.clear();
        sumSquares[0] = sumSquares[1] = 0;
        sampleCount = 0;
        if(audioStatus) audioStatus->setText("PC audio: off");
    }
    void consumeAudio()
    {
        pcm.append(audio->readAllStandardOutput());
        const qsizetype usable = pcm.size() & ~qsizetype(3);
        const unsigned char* bytes = reinterpret_cast<const unsigned char*>(pcm.constData());
        for(qsizetype i = 0; i < usable; i += 4)
        {
            for(int channel = 0; channel < 2; ++channel)
            {
                const qsizetype offset = i + channel * 2;
                const quint16 raw = quint16(bytes[offset]) | (quint16(bytes[offset + 1]) << 8);
                const double sample = static_cast<qint16>(raw) / 32768.0;
                sumSquares[channel] += sample * sample;
            }
            ++sampleCount;
        }
        pcm.remove(0, usable);
    }
    void updateVU()
    {
        for(int channel = 0; channel < 2; ++channel)
        {
            const double rms = sampleCount ? std::sqrt(sumSquares[channel] / sampleCount) : 0.0;
            const double target = std::clamp(rms * 12.0, 0.0, 1.0);
            envelope[channel] = target > envelope[channel] ? target : envelope[channel] * 0.72;
        }
        // This frame changes color intensity; it does not control LED count.
        const double leftLevel = std::pow(envelope[0], 1.7);
        const double rightLevel = std::pow(envelope[1], 1.7);
        // Left strip is blue/cyan; right strip is orange, matching Metroid Sequence.
        writeVU(leftLevel, ToRGBColor(0x08, 0x8F, 0xA8));
        if(second)
        {
            second->brightnessFloor = brightnessFloor;
            second->writeVU(rightLevel, ToRGBColor(0xFF, 0x65, 0x00));
        }
        if(audioStatus)
            audioStatus->setText(QString("Audio level: left %1% · right %2%")
                                 .arg(qRound(leftLevel * 100)).arg(qRound(rightLevel * 100)));
        sumSquares[0] = sumSquares[1] = 0.0;
        sampleCount = 0;
    }

    OpenRGBPluginAPIInterface* api = nullptr;
    QWidget* widget = nullptr;
    QLineEdit* address = nullptr;
    QLabel* status = nullptr;
    RGBControllerInterface* rgb = nullptr;
    std::unique_ptr<QLowEnergyController> controller;
    std::unique_ptr<QLowEnergyService> service;
    QLowEnergyCharacteristic characteristic;
    QBluetoothDeviceDiscoveryAgent* scanner = nullptr;
    bool second_device = false;
    ElkPlugin* second = nullptr;
    QPushButton* vuButton = nullptr;
    QLabel* audioStatus = nullptr;
    QLabel* brightnessLabel = nullptr;
    QSlider* brightnessSlider = nullptr;
    QProcess* audio = nullptr;
    QTimer* vuTimer = nullptr;
    bool vuEnabled = true;
    double brightnessFloor = 0.25;
    QByteArray pcm;
    double sumSquares[2] = {0.0, 0.0};
    double envelope[2] = {0.0, 0.0};
    unsigned long sampleCount = 0;
};

#include "plugin.moc"
