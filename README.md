# STM32 Smart Headlight

Buta Noris Ionuț

This project is a prototype of a smart headlight for a car. The headlight stays level when the front of the car goes up or down, and it turns on by itself when it gets dark.

### Project video

[![Project video](https://img.youtube.com/vi/xtVIIzk4ZnM/hqdefault.jpg)](https://www.youtube.com/shorts/xtVIIzk4ZnM)

## How it works

**Level headlight.** The MPU6050 sensor measures the angle of the car (pitch). The STM32 reads this angle and turns the servo motor in the opposite direction, so the light stays on the road.

**Automatic light.** A photoresistor measures the light around the car. When it gets dark, the STM32 turns on the headlight (a LED).

**Display.** The OLED screen shows the angle in degrees, the servo pulse and the state of the headlight (ON or OFF).

## Components

- Nucleo-L476RG board (STM32L476RG microcontroller)
- MPU6050 accelerometer: measures the angle (pitch)
- SG90 servo motor: moves the headlight
- SSD1306 OLED display, 128 x 64 pixels, I2C
- Photoresistor and LM358N op-amp: measure the light. I used the op-amp as a buffer, so the ADC reading is stable.
- LED and 2N2222 transistor: the headlight. The transistor gives the current for the LED, so the board is protected if I want to use a stronger LED.

## Pins (set in STM32CubeMX)

- PA0 (A0 on the Nucleo): ADC1 channel 5, connected to the output of the LM358 (light sensor)
- PA8 (D7): PWM signal from TIM1 channel 1, connected to the signal wire of the servo
- PA5 (D13): GPIO output, connected to the 2N2222 transistor (headlight). PA5 is also the green LED of the Nucleo, so this LED lights together with the headlight.
- PB8 (D15): I2C1 SCL, connected to the MPU6050 and to the OLED
- PB9 (D14): I2C1 SDA, connected to the MPU6050 and to the OLED

The MPU6050 (address 0x68) and the OLED (address 0x3C) use the same I2C bus, at 400 kHz. The system clock of the STM32 is 80 MHz.

## How I measure the angle

The MPU6050 gives the acceleration on the X axis as a number between -32768 and 32767. At 1 g (when the sensor is vertical) the value is 16384. I divide the value by 182, because 16384 / 90 = 182. So I get 0 degrees when the sensor is flat and 90 degrees when it is vertical:

Pitch = raw value / 182

This is a simple way to get the angle. It is exact at 0 and at 90 degrees. Between them it shows a bigger number than the real angle, but it is good enough to move the servo the right way.

The value from the sensor changes a little all the time, so the servo would shake. I added a simple filter: I keep 80% of the old angle and add 20% of the new one:

Pitch = 0.2 * new value + 0.8 * old value

This way the angle changes slowly, without jumps.

## Servo

I use TIM1 to make the PWM signal for the servo. The timer clock is 80 MHz and the Prescaler is 79, so the timer counts at 1 MHz (one step = 1 microsecond). The ARR (Period) is 19999, so one period is 20000 microseconds = 20 ms (50 Hz). This is the signal an SG90 servo needs.

The value in the CCR1 register is the length of the pulse in microseconds:

- 1000 (1 ms): one end
- 1500 (1.5 ms): middle position
- 2000 (2 ms): the other end

From the angle I calculate the pulse like this:

Pulse = 1500 - Pitch * 8.5

The minus sign makes the servo turn against the angle. I keep the pulse between 1000 and 2000, so the servo does not try to go past its limits.

Example: for Pitch = 10.3 degrees, Pulse = 1500 - 87 = 1413.

## Headlight

The ADC has 12 bits, so the light sensor gives a value from 0 to 4095 (2^12 - 1 = 4095). I chose a threshold of 1400:

- value under 1400: it is dark, the headlight is ON
- value of 1400 or more: it is light, the headlight is OFF

1400 is about 1.13 V: 1400 / 4095 * 3.3 V = 1.13 V.

## OLED screen

The screen shows 3 lines:

```
Pitch: 10.3 grade
PWM:   1413
Far:   OFF
```

- line 1: the angle in degrees ("grade" means degrees)
- line 2: the servo pulse in microseconds
- line 3: the headlight, ON or OFF ("Far" means headlight)

If the sensor did not answer yet (the angle is exactly 0), the first line shows "Eroare!" (error). The texts on the screen are in Romanian, like in the video.

## How the code works

All my code is in `Core/Src/main.c`. At the start the program wakes up the MPU6050, starts the OLED and starts the PWM for the servo. Then the main loop repeats 5 steps:

1. `read_pitch()` reads the angle from the MPU6050 and filters it
2. `update_servo()` calculates the pulse and moves the servo
3. `update_headlight()` reads the light sensor and turns the headlight ON or OFF
4. `show_status_screen()` shows everything on the OLED
5. `HAL_Delay(50)` waits 50 ms

For the OLED I used the [stm32-ssd1306](https://github.com/afiskon/stm32-ssd1306) library. Its settings are in `Core/Inc/ssd1306_conf.h`.

## Files

- `Core/Src/main.c`: my code
- `Core/Src/ssd1306.c` and `Core/Src/ssd1306_fonts.c`: the OLED library
- `far_smart.ioc`: the STM32CubeMX configuration
- `Drivers`: the HAL and CMSIS files from ST