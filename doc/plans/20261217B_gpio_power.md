* Goal

Save battery life by powering the DS18B20 sensors 
through a GPIO instead of VDD.

When the ESP32 is in deep sleep (the majority of
the time), there will be no paristic power draw.

** See https://github.com/marcpawl/esp32_sensors/issues/292

* Requirements

- Change wokwi

- espidfcpp:  Create classes PowerGpio, SoftPowerGpio,
  simmilar to Led and SoftLed.
  Classes should have methods on(), off().

  Make changes to hal_stub if needed to suport SoftLed.

- logic::Board should have a PowerGpio instance
  on pin thermo::hardware_config::kPower

- thermo::simulator::BoardSimulator should have a
  SoftPowerGpio on pin thermo::hardware_config::kSoftPower

- thermo::logic::Application::initialize_state
  power needs to be turned on
 
- unit tests

