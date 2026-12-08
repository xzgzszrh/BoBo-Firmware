#pragma once
// No accelerometer in the host motor fixture. HalHaptics still calls the
// firmware's tilt-suppression hook whenever a pulse succeeds.
struct StubTiltSensor { void suppressFor(unsigned long) {} };
inline StubTiltSensor halTiltSensor;
