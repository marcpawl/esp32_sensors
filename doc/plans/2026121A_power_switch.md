Goal: The DPST switch (Config-off-On) is being 
replaced with two on-off switches.  

The first switch is power.  With power off, the ESP
dev board will have no power.  On enables power
to the 3.3V pin.

The second switch is the mode switch.  Config: on,
Run: off. GPIO_NUM_1 will continue to be used,
and GPIO_NUM_2 will become unused.

Tasks:

Update thermo::logic::mode_from_switches.
Remove thermo::simulator::BoardSimulator::soft_switch_run.
Remove thermo::logic::Board::switch_run_
Remove thermo::logic::Mode::kOff
Remove thermo::logic::Mode::kInvalid

In wokwi remove sw_run

Update documentation.



