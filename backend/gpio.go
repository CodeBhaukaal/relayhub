package main

import "strconv"

// ESP32-WROOM-32 (DevKitC 38-pin) GPIO catalog. The UI draws the board from
// this list and the API/firmware validate channel pins against it.
//
// Channel kinds:
//   relay  – on/off output (relay, SSR, LED, buzzer, MOSFET, contactor coil…)
//   input  – digital input (push button, PIR, door/reed, IR obstacle, float switch…)
//   analog – ADC input 0..4095 (potentiometer, LDR, soil moisture, gas sensor…)
// Analog is ADC1 only: ADC2 pins cannot be read while Wi-Fi is on.

type GpioPin struct {
	Gpio   int    `json:"gpio"`
	Name   string `json:"name"`   // silkscreen label
	Level  string `json:"level"`  // safe | caution | input-only | blocked
	Out    bool   `json:"out"`    // can drive relay/output
	In     bool   `json:"in"`     // digital input
	Adc    bool   `json:"adc"`    // analog input usable with Wi-Fi
	Pullup bool   `json:"pullup"` // internal pull-up available
	Note   string `json:"note"`
}

var gpioCatalog = []GpioPin{
	{0, "IO0", "blocked", false, false, false, true, "BOOT button – used for the recovery portal"},
	{1, "TX", "blocked", false, false, false, true, "USB serial TX"},
	{2, "IO2", "blocked", false, false, false, true, "On-board status LED"},
	{3, "RX", "blocked", false, false, false, true, "USB serial RX"},
	{4, "IO4", "safe", true, true, false, true, ""},
	{5, "IO5", "caution", true, true, false, true, "Strapping pin – outputs a short pulse at boot"},
	{6, "CLK", "blocked", false, false, false, false, "Internal SPI flash"},
	{7, "D0", "blocked", false, false, false, false, "Internal SPI flash"},
	{8, "D1", "blocked", false, false, false, false, "Internal SPI flash"},
	{9, "D2", "blocked", false, false, false, false, "Internal SPI flash"},
	{10, "D3", "blocked", false, false, false, false, "Internal SPI flash"},
	{11, "CMD", "blocked", false, false, false, false, "Internal SPI flash"},
	{12, "IO12", "caution", true, true, false, true, "Strapping pin – must be LOW at boot or the board will not start"},
	{13, "IO13", "safe", true, true, false, true, ""},
	{14, "IO14", "safe", true, true, false, true, "Short PWM pulse at boot"},
	{15, "IO15", "caution", true, true, false, true, "Strapping pin – outputs a short pulse at boot"},
	{16, "IO16", "safe", true, true, false, true, ""},
	{17, "IO17", "safe", true, true, false, true, ""},
	{18, "IO18", "safe", true, true, false, true, ""},
	{19, "IO19", "safe", true, true, false, true, ""},
	{21, "IO21", "safe", true, true, false, true, "Default I2C SDA"},
	{22, "IO22", "safe", true, true, false, true, "Default I2C SCL"},
	{23, "IO23", "safe", true, true, false, true, ""},
	{25, "IO25", "safe", true, true, false, true, "DAC1"},
	{26, "IO26", "safe", true, true, false, true, "DAC2"},
	{27, "IO27", "safe", true, true, false, true, ""},
	{32, "IO32", "safe", true, true, true, true, "ADC1"},
	{33, "IO33", "safe", true, true, true, true, "ADC1"},
	{34, "IO34", "input-only", false, true, true, false, "Input only, no internal pull-up – use external resistor"},
	{35, "IO35", "input-only", false, true, true, false, "Input only, no internal pull-up – use external resistor"},
	{36, "VP", "input-only", false, true, true, false, "Input only, no internal pull-up – use external resistor"},
	{39, "VN", "input-only", false, true, true, false, "Input only, no internal pull-up – use external resistor"},
}

var gpioByNum = func() map[int]GpioPin {
	m := map[int]GpioPin{}
	for _, p := range gpioCatalog {
		m[p.Gpio] = p
	}
	return m
}()

// pinAllows reports whether a pin can host a channel of the given kind.
func pinAllows(gpio int, kind string) bool {
	p, ok := gpioByNum[gpio]
	if !ok {
		return false
	}
	switch kind {
	case "relay":
		return p.Out
	case "input":
		return p.In
	case "analog":
		return p.Adc
	}
	return false
}

func validKind(k string) bool { return k == "relay" || k == "input" || k == "analog" }

func kindLabel(k string, id int) string {
	switch k {
	case "input":
		return "Input " + strconv.Itoa(id)
	case "analog":
		return "Sensor " + strconv.Itoa(id)
	}
	return "Relay " + strconv.Itoa(id)
}
