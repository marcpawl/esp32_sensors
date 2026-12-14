Goal:
Have the simulator driver (scripts/donny.py),
pretend to have temperature sensors.  

The simulator should consume the fake sensors and
values (TemperatureSensorReading) and have the
temperatures returned by the hal_stub.

The driver should have command for adding, and 
removing a sensor, and setting the temperature
value.

sensor add DEVICE_ID
sensor remove DEVICE_ID
sensor set DEVICE_ID to TEMPERATURE

The sensors should be shown in the board panel.
