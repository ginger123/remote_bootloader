#include <Arduino.h>

extern "C" void app_main(void)
{
	initArduino();
	Serial.begin(115200);

	unsigned long counter = 0;
	while (true) {
		Serial.printf("[MAIN_APP] Counter: %lu\r\n", counter++);
		delay(1000);
	}
}
