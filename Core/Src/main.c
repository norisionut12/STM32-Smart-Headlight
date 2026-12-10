/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    main.c
  * @brief   Smart headlight: the headlight stays level and turns ON in the dark
  *          Nucleo-L476RG, MPU6050, SG90 servo, light sensor, LED and SSD1306 OLED
  ******************************************************************************
  *
  * What the program does:
  *   The main loop does these 5 steps again and again:
  *     1. read the angle (pitch) from the MPU6050 and filter it
  *     2. move the servo in the opposite direction, so the headlight stays level
  *     3. read the light sensor with the ADC and turn the headlight ON when it is dark
  *     4. show the angle, the servo pulse and the headlight state on the OLED
  *     5. wait 50 ms
  *
  * The texts on the OLED are in Romanian, like in the video:
  *   grade = degrees, Far = headlight, Eroare = error.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>           /* sprintf: makes the texts with numbers for the OLED */
#include "ssd1306.h"         /* OLED library (SSD1306 with I2C) */
#include "ssd1306_fonts.h"   /* fonts for the OLED */
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* MPU6050 accelerometer, on I2C1 */
#define MPU6050_ADDR             0xD0    /* I2C address 0x68, moved 1 bit to the left for the HAL */
#define MPU6050_REG_PWR_MGMT_1   0x6B    /* power register: write 0 to wake up the sensor */
#define MPU6050_REG_ACCEL_X      0x3B    /* first register of the X acceleration (2 bytes) */

/* The raw value of the MPU6050 is divided by this number to get degrees.
 * At 1 g the sensor gives 16384 (range +-2 g) and 16384 / 90 = 182,
 * so 1 g (sensor vertical) gives 90. */
#define RAW_TO_DEGREES           182.0f

/* Filter: how much of the new reading is used (0.2 = 20 %).
 * The other 80 % is the old value, so the servo does not shake. */
#define FILTER_NEW_PART          0.2f

/* SG90 servo: the pulse is in microseconds (TIM1 counts in microseconds) */
#define SERVO_CENTER             1500    /* 1.5 ms: middle position */
#define SERVO_MIN                1000    /* 1 ms: one end */
#define SERVO_MAX                2000    /* 2 ms: the other end */
#define SERVO_US_PER_DEGREE      8.5f    /* how much the pulse changes for 1 degree */

/* Light sensor: below this ADC value it is dark and the headlight turns ON */
#define DARK_THRESHOLD           1400

/* Headlight: the LED is driven by the 2N2222 transistor from PA5 */
#define HEADLIGHT_PORT           GPIOA
#define HEADLIGHT_PIN            GPIO_PIN_5

/* Pause at the end of every loop */
#define LOOP_DELAY_MS            50

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
ADC_HandleTypeDef hadc1;

I2C_HandleTypeDef hi2c1;

TIM_HandleTypeDef htim1;

UART_HandleTypeDef huart2;

/* USER CODE BEGIN PV */

float    pitch        = 0.0f;   /* filtered angle in degrees (0 until the sensor answers) */
int32_t  servo_pulse  = 0;      /* servo pulse in microseconds: 1000 to 2000 */
uint32_t light_value  = 0;      /* light sensor value (ADC): 0 to 4095 */
uint8_t  headlight_on = 0;      /* 1 = headlight ON, 0 = headlight OFF */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void MX_ADC1_Init(void);
static void MX_I2C1_Init(void);
static void MX_TIM1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ============================================================================
 *  MPU6050 accelerometer
 * ============================================================================
 */

/* The MPU6050 starts in sleep mode. Writing 0 in the power register wakes it up. */
void mpu6050_init(void)
{
    uint8_t data = 0x00;
    HAL_I2C_Mem_Write(&hi2c1, MPU6050_ADDR, MPU6050_REG_PWR_MGMT_1, I2C_MEMADD_SIZE_8BIT, &data, 1, 100);
}

/* ============================================================================
 *  Step 1: read the angle (pitch)
 * ============================================================================
 *
 *  Reads the X acceleration (2 bytes) and changes it to degrees.
 *  Then the filter mixes 20 % of the new value with 80 % of the old value.
 *  If the sensor does not answer, pitch keeps the old value.
 */
void read_pitch(void)
{
    uint8_t data[2] = {0};
    float new_pitch = 0.0f;

    if (HAL_I2C_Mem_Read(&hi2c1, MPU6050_ADDR, MPU6050_REG_ACCEL_X, I2C_MEMADD_SIZE_8BIT, data, 2, 10) == HAL_OK)
    {
        int16_t accel_x = (int16_t)((data[0] << 8) | data[1]);   /* first byte is the high part */
        new_pitch = (float)accel_x / RAW_TO_DEGREES;
        pitch = (FILTER_NEW_PART * new_pitch) + ((1.0f - FILTER_NEW_PART) * pitch);
    }
}

/* ============================================================================
 *  Step 2: move the servo
 * ============================================================================
 *
 *  The servo turns against the angle, so the headlight stays level:
 *  pulse = 1500 - pitch * 8.5, kept between 1000 and 2000 microseconds.
 */
void update_servo(void)
{
    servo_pulse = SERVO_CENTER - (int32_t)(pitch * SERVO_US_PER_DEGREE);

    /* Limits for the SG90 (1 ms to 2 ms) */
    if (servo_pulse < SERVO_MIN)
    {
        servo_pulse = SERVO_MIN;
    }
    if (servo_pulse > SERVO_MAX)
    {
        servo_pulse = SERVO_MAX;
    }

    /* Write the pulse in the CCR1 register of TIM1 (the PWM signal on PA8) */
    __HAL_TIM_SET_COMPARE(&htim1, TIM_CHANNEL_1, (uint32_t)servo_pulse);
}

/* ============================================================================
 *  Step 3: the headlight
 * ============================================================================
 *
 *  Reads the light sensor (photoresistor + LM358 buffer) with the ADC.
 *  Below 1400 it is dark: the headlight turns ON. Otherwise it turns OFF.
 *  If the ADC does not answer in 10 ms, the screen shows OFF and the LED
 *  stays as it was.
 */
void update_headlight(void)
{
    headlight_on = 0;

    HAL_ADC_Start(&hadc1);

    if (HAL_ADC_PollForConversion(&hadc1, 10) == HAL_OK)
    {
        light_value = HAL_ADC_GetValue(&hadc1);

        if (light_value < DARK_THRESHOLD)
        {
            HAL_GPIO_WritePin(HEADLIGHT_PORT, HEADLIGHT_PIN, GPIO_PIN_SET);      /* dark: ON */
            headlight_on = 1;
        }
        else
        {
            HAL_GPIO_WritePin(HEADLIGHT_PORT, HEADLIGHT_PIN, GPIO_PIN_RESET);    /* light: OFF */
            headlight_on = 0;
        }
    }

    HAL_ADC_Stop(&hadc1);
}

/* ============================================================================
 *  Step 4: the OLED display (SSD1306, 128 x 64 pixels, I2C)
 * ============================================================================
 *
 *  The library draws everything in a buffer in RAM. After that,
 *  ssd1306_UpdateScreen() sends the whole buffer to the display with I2C.
 *
 *  The screen has 3 lines:
 *      Pitch: 12.3 grade         line 1: the angle (or "Eroare!")
 *      PWM:   1396               line 2: the servo pulse
 *      Far:   ON                 line 3: the headlight
 */
void show_status_screen(void)
{
    char text[32];    /* sprintf writes the texts with numbers here */

    ssd1306_Fill(Black);    /* clear the whole buffer */

    /* Line 1: the angle. If it is still exactly 0, the sensor did not
     * answer yet, so the screen shows "Eroare!" (error). */
    ssd1306_SetCursor(0, 0);
    if (pitch == 0.0f)
    {
        ssd1306_WriteString("Eroare!", Font_7x10, White);
    }
    else
    {
        sprintf(text, "Pitch: %.1f grade", pitch);
        ssd1306_WriteString(text, Font_7x10, White);
    }

    /* Line 2: the servo pulse in microseconds */
    sprintf(text, "PWM:   %ld", servo_pulse);
    ssd1306_SetCursor(0, 16);
    ssd1306_WriteString(text, Font_7x10, White);

    /* Line 3: the headlight */
    ssd1306_SetCursor(0, 32);
    if (headlight_on)
    {
        ssd1306_WriteString("Far:   ON", Font_7x10, White);
    }
    else
    {
        ssd1306_WriteString("Far:   OFF", Font_7x10, White);
    }

    ssd1306_UpdateScreen();    /* send the buffer to the OLED */
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */
  /* The CubeMX code below starts the HAL, sets the system clock to 80 MHz and
   * starts the peripherals: GPIO (headlight), USART2 (not used), ADC1 (light
   * sensor), I2C1 (MPU6050 and OLED) and TIM1 (servo). */
  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_USART2_UART_Init();
  MX_ADC1_Init();
  MX_I2C1_Init();
  MX_TIM1_Init();
  /* USER CODE BEGIN 2 */

  /* ---- Start ---- */
  mpu6050_init();                              /* wake up the MPU6050 */
  ssd1306_Init();                              /* start the OLED */
  HAL_TIM_PWM_Start(&htim1, TIM_CHANNEL_1);    /* start the servo signal on PA8 */

  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* ---- Main loop ---- */
    read_pitch();                /* 1. read the angle from the MPU6050 */
    update_servo();              /* 2. move the servo against the angle */
    update_headlight();          /* 3. headlight ON when it is dark */
    show_status_screen();        /* 4. show everything on the OLED */
    HAL_Delay(LOOP_DELAY_MS);    /* 5. wait 50 ms */
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  *        The HSI oscillator (16 MHz) goes to the PLL:
  *        16 MHz / 1 * 10 / 2 = 80 MHz system clock.
  *        TIM1 and I2C1 use this 80 MHz clock.
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 10;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV7;
  RCC_OscInitStruct.PLL.PLLQ = RCC_PLLQ_DIV2;
  RCC_OscInitStruct.PLL.PLLR = RCC_PLLR_DIV2;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_4) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief ADC1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_ADC1_Init(void)
{

  /* USER CODE BEGIN ADC1_Init 0 */
  /* ADC1 reads the light sensor on PA0 (channel 5) with 12 bits (0 to 4095).
   * Continuous mode is on, but update_headlight() starts and stops the ADC
   * in every loop, so it reads one value each time. */
  /* USER CODE END ADC1_Init 0 */

  ADC_MultiModeTypeDef multimode = {0};
  ADC_ChannelConfTypeDef sConfig = {0};

  /* USER CODE BEGIN ADC1_Init 1 */

  /* USER CODE END ADC1_Init 1 */

  /** Common config
  */
  hadc1.Instance = ADC1;
  hadc1.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV1;
  hadc1.Init.Resolution = ADC_RESOLUTION_12B;
  hadc1.Init.DataAlign = ADC_DATAALIGN_RIGHT;
  hadc1.Init.ScanConvMode = ADC_SCAN_DISABLE;
  hadc1.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
  hadc1.Init.LowPowerAutoWait = DISABLE;
  hadc1.Init.ContinuousConvMode = ENABLE;
  hadc1.Init.NbrOfConversion = 1;
  hadc1.Init.DiscontinuousConvMode = DISABLE;
  hadc1.Init.ExternalTrigConv = ADC_SOFTWARE_START;
  hadc1.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
  hadc1.Init.DMAContinuousRequests = DISABLE;
  hadc1.Init.Overrun = ADC_OVR_DATA_PRESERVED;
  hadc1.Init.OversamplingMode = DISABLE;
  if (HAL_ADC_Init(&hadc1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure the ADC multi-mode
  */
  multimode.Mode = ADC_MODE_INDEPENDENT;
  if (HAL_ADCEx_MultiModeConfigChannel(&hadc1, &multimode) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Regular Channel
  */
  sConfig.Channel = ADC_CHANNEL_5;
  sConfig.Rank = ADC_REGULAR_RANK_1;
  sConfig.SamplingTime = ADC_SAMPLETIME_2CYCLES_5;
  sConfig.SingleDiff = ADC_SINGLE_ENDED;
  sConfig.OffsetNumber = ADC_OFFSET_NONE;
  sConfig.Offset = 0;
  if (HAL_ADC_ConfigChannel(&hadc1, &sConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ADC1_Init 2 */

  /* USER CODE END ADC1_Init 2 */

}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */
  /* I2C1 is used for the MPU6050 (address 0x68) and for the OLED (address 0x3C):
   * PB8 = SCL, PB9 = SDA, fast mode (400 kHz). */
  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x00F12981;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief TIM1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM1_Init(void)
{

  /* USER CODE BEGIN TIM1_Init 0 */
  /* TIM1 channel 1 makes the servo signal on PA8:
   *   timer clock = 80 MHz / (Prescaler + 1) = 80 MHz / 80 = 1 MHz,
   *   so one timer step = 1 microsecond
   *   period = Period + 1 = 20000 microseconds = 20 ms (50 Hz), like a servo needs
   *   CCR1 = pulse in microseconds (1000 to 2000), set by update_servo() */
  /* USER CODE END TIM1_Init 0 */

  TIM_ClockConfigTypeDef sClockSourceConfig = {0};
  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};
  TIM_BreakDeadTimeConfigTypeDef sBreakDeadTimeConfig = {0};

  /* USER CODE BEGIN TIM1_Init 1 */

  /* USER CODE END TIM1_Init 1 */
  htim1.Instance = TIM1;
  htim1.Init.Prescaler = 79;
  htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim1.Init.Period = 19999;
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_Base_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sClockSourceConfig.ClockSource = TIM_CLOCKSOURCE_INTERNAL;
  if (HAL_TIM_ConfigClockSource(&htim1, &sClockSourceConfig) != HAL_OK)
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterOutputTrigger2 = TIM_TRGO2_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim1, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 0;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
  sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  sBreakDeadTimeConfig.OffStateRunMode = TIM_OSSR_DISABLE;
  sBreakDeadTimeConfig.OffStateIDLEMode = TIM_OSSI_DISABLE;
  sBreakDeadTimeConfig.LockLevel = TIM_LOCKLEVEL_OFF;
  sBreakDeadTimeConfig.DeadTime = 0;
  sBreakDeadTimeConfig.BreakState = TIM_BREAK_DISABLE;
  sBreakDeadTimeConfig.BreakPolarity = TIM_BREAKPOLARITY_HIGH;
  sBreakDeadTimeConfig.BreakFilter = 0;
  sBreakDeadTimeConfig.Break2State = TIM_BREAK2_DISABLE;
  sBreakDeadTimeConfig.Break2Polarity = TIM_BREAK2POLARITY_HIGH;
  sBreakDeadTimeConfig.Break2Filter = 0;
  sBreakDeadTimeConfig.AutomaticOutput = TIM_AUTOMATICOUTPUT_DISABLE;
  if (HAL_TIMEx_ConfigBreakDeadTime(&htim1, &sBreakDeadTimeConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM1_Init 2 */

  /* USER CODE END TIM1_Init 2 */
  HAL_TIM_MspPostInit(&htim1);

}

/**
  * @brief USART2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART2_UART_Init(void)
{

  /* USER CODE BEGIN USART2_Init 0 */
  /* USART2 is the virtual COM port of the Nucleo (it uses the ST-LINK USB cable).
   * CubeMX adds it by default. This project does not use it. */
  /* USER CODE END USART2_Init 0 */

  /* USER CODE BEGIN USART2_Init 1 */

  /* USER CODE END USART2_Init 1 */
  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  huart2.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
  huart2.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
  if (HAL_UART_Init(&huart2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART2_Init 2 */

  /* USER CODE END USART2_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */
  /* PA5 is the output for the headlight (it goes to the 2N2222 transistor).
   * It starts at 0, so the headlight is OFF after reset. On the Nucleo, PA5 is
   * also the green LED LD2, so this LED lights together with the headlight.
   * PC13 (blue button B1) is added by CubeMX for the Nucleo board. It is not used. */
  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOH_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, GPIO_PIN_RESET);

  /*Configure GPIO pin : B1_Pin */
  GPIO_InitStruct.Pin = B1_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_IT_FALLING;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  HAL_GPIO_Init(B1_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : PA5 */
  GPIO_InitStruct.Pin = GPIO_PIN_5;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* Runs when a CubeMX init function fails: the interrupts are stopped
   * and the program stays here */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */

  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
