

// TODO(AI!) stub make this file real code, implement in a
// .cpp file, and add unit tests
//


namespace thermo::espidfcpp {
	constexpr size_t kMaxDevices_ = 3;

        // Onewire device identifier
	using DeviceId = utility::static_vector<std::byte, 64>;

	// DS18B20 Temperature sensor
	struct TemperatureSensorReading {
		DeviceId device_id_;
		std::optional<CentiCelsius> temperature_;
	};

	using Readings = static_vector<TemperatureSensorReading, kMaxDevices>;

	class OneWire {

	// Abort on failure
	void init() noexcept;

	Readings read() noexcept;
}
}
