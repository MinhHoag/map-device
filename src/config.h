#pragma once

#define DISPLAY_DATA_PIN D0
#define DISPLAY_CLOCK_PIN D1
#define DISPLAY_CS_PIN D2
#define DISPLAY_DC_PIN D3
#define DISPLAY_RESET_PIN D4
#define DISPLAY_BUSY_PIN D6
#define PIEZO_PIN D7 // rewired from D5
#define MOTOR_PIN D5 // motor is disabled below; moved off the buzzer pin
#define MENU_PIN D8
#define REC_PIN D9
#define ACTION_PIN D10

#define MIC_CLOCK_PIN 42
#define MIC_DATA_PIN 41

// The pin map connects the piezo directly. Set true after installing the
// required 100-ohm series resistor.
constexpr bool piezoWiringVerified = true;

// The mapped 2N2222 and 1N4148 are not rated for this motor's startup current.
// Set true only after fitting a suitable motor switch and flyback diode and
// verifying that the motor supply can handle the startup current.
constexpr bool motorWiringVerified = false;
