/**
  ******************************************************************************
  * @file    main.c
  * @author  MCU Application Team
  * @brief   Main program body
  ******************************************************************************
  * @attention
  *
  * Date:    18-Dec-2026
  * Author:  David Waskevich
  *
  * Description: Green Bay Packers IoT Game Day Scoreboard
	*
  * Geek Bar Pulse reverse engineered documentation:
  *    https://github.com/schlae/VapeRE/tree/main/BD0027
  *              
  * Hardware:    Puya PY32f030EK28 Cortex-M0
  *              -> 64k Flash, 8k SRAM, 32-QFN 5x5 package
	*							 https://www.py32.org/en/mcu/PY32F030xx.html
	*
	*    					 ESP-12F WeMOS D1 Mini 2.4GHz 802.11 b/g/n WiFi Module
  *              -> ESP8266 32-bit, 80/160 MHz WiFi SoC
	*							 -> 4MB serial Flash (under shield)
	*							 -> Serial Tx used for intra-system communication to Geek Bar MCU
	*							 https://lastminuteengineers.com/wemos-d1-mini-pinout-reference/  *
  *
  * IDEs:        Keil MDK-ARM v5.43a uVision 5
  *							 Arduino v2.3.11
  *
  * Wiring:      SWD interface exposed on USB-C charging port (CC1/CC2)
	*							   -> SWDIO - PA13, SWCLK - PA14
  *                -> NOTE -> Normal state of unit is in deep sleep (or stop), SWD interface
  *                    is normally unavailable. Slide switch wakes unit and provides
	*								     small connect window. Can also plug in charger to wake unit.
  *              See schematic for feature element mapping (i.e. RGB LEDs, display, etc)
	*							   -> https://github.com/schlae/VapeRE/tree/main/BD0027
  *              Charging indicator from LP4068 Li-Ion controller - PF1
  *              Charge current programming output - PF0
  *              3-position slide switch - PA7 (use ADC to resolve position)
  *              RGB LED ring (16 tri-color smt LEDs)
  *							  -> Red PA5, Green PA4, Blue PA2
  *							  -> note - each color driven by FET
  *              MOSFET coil drives:
  *							  -> TB1 - PA1, Sense input PA6
  *							  -> TB2 - PA0, Sense input PA3
  *
  * Peripheral setup:
  *              UART - USART1 ... re-purpose TB2 sense input (PA3) for USART Rx (AF1):
	*									-> Rx = PA3 (AF1), Tx = N/A (Rx-only)
  *              LED matrix timer - TIM16 (auto-reload mode, 1.6 ms interrupt)
  *              RGB PWM:
  *							  - Red   (PA5) TIM3_CH2 (AF13)
  *							  - Green (PA4) TIM3_CH3 (AF13)
  *							  - Blue  (PA2) TIM3_CH1 (AF13)
  *              TB1/TB2 PWM (MOSFET coil drives):
  *							  - TB1 (PA1) - WiFi module power control
  *							  - TB2 (PA0) - not used
  *              Program/Debug - SWD ... PA13 (SWDIO)/PA14 (SWDCK)
  *
  * Usage:       
  *
  * Update 18-Dec-2026:
  *		
	*
  * <h2><center>&copy; Copyright (c) 2023 Puya Semiconductor Co.
  * All rights reserved.</center></h2>
  *
  * This software component is licensed by Puya under BSD 3-Clause license,
  * the "License"; You may not use this file except in compliance with the
  * License. You may obtain a copy of the License at:
  *                        opensource.org/licenses/BSD-3-Clause
  *
  ******************************************************************************
  * @attention
  *
  * <h2><center>&copy; Copyright (c) 2016 STMicroelectronics.
  * All rights reserved.</center></h2>
  *
  * This software component is licensed by ST under BSD 3-Clause license,
  * the "License"; You may not use this file except in compliance with the
  * License. You may obtain a copy of the License at:
  *                        opensource.org/licenses/BSD-3-Clause
  *
  ******************************************************************************
  */

/* Includes ------------------------------------------------------------------*/
#include <string.h>
//#include <stdbool.h>
#include "main.h"
#include "gpio_defines.h"
#include "display.h"
#include "leds.h"
#include "slide_switch.h"
#include "battery.h"
#include "scheduler.h"
#include "ui.h"
#include "adc.h"
#include "rgb_pwm.h"
#include "uart.h"

/* Private define ------------------------------------------------------------*/
/* djjw */
#define INACTIVITY_TIMEOUT	(20000)
#define DEBUG_DEVELOP				0
#define SLEEP_ENABLED				0
#define UART_FIFO_SIZE			12

/* Private variables ---------------------------------------------------------*/
bool low_power_enable_flag = true; /* global variable to authorize entering low power */
uint32_t inactivity_timestamp;
volatile uint8_t rxFIFO[UART_FIFO_SIZE];
uint8_t rxByte;
bool rxPacketReady = 0;
slide_switch_position_t system_state = SWITCH_NORMAL;

/* enum to define game status (i.e. pre-game/game-day, live, final */
enum 
{
	NONE = 0,
	PRE_GAME,
	LIVE,
	FINAL
};

/* UART packet from WiFi module with game stats */
typedef struct __attribute__((packed)) {
    uint8_t state;      // 0=None, 1=Pre, 2=Live, 3=Final
    uint8_t team_score;
    uint8_t opp_score;
    uint8_t quarter;
    char		opp_abbr[4]; // Null-terminated for easy display lookup
    uint8_t led_mode;   // 0=Idle, 1=Green, 2=Yellow, 3=Red
    uint8_t flags;        // Bit 0: Team Home, Bit 1: Error
		uint8_t team_timeouts;  // 0..3
    uint8_t opp_timeouts; // 0..3
		uint8_t possession;
} GameState_t;

//volatile GameState_t game_state = {0};
GameState_t game_state = {0};
static GameState_t previous_game_state = {0};
static bool have_game_stats_changed = false;
bool force_new_packet = false;

extern UART_HandleTypeDef huart1;
extern taskId_t game_animation_task_id;

/* Private user code ---------------------------------------------------------*/
/* Private macro -------------------------------------------------------------*/
/* Private function prototypes -----------------------------------------------*/
void APP_SystemClockConfig(void);
static void GPIO_Init(void);

/**
  * @brief  Main program.
  * @retval int
  */
int main(void)
{
	uint8_t number_tasks;
	
  /* Reset of all peripherals, Initializes the Systick. */
  HAL_Init();
  
  /* Configure the system clock */
  APP_SystemClockConfig();
	
	/* initialize board-level features */
	leds_init();
	adc_init();
	slide_switch_init();
	battery_init();
	scheduler_init();
	GPIO_Init(); /* djjw - initialize pins (note - RGB PWM & UART Rx pins configured in py32f0xx_hal_msp.c ... see Puya code example) */
	rgb_pwm_init();
	uart_init();

	/* initialize ui ... register tasks (note - tasks can be rescheduled or suspended in ui.c using task_id) */
	number_tasks = ui_init();
	display_decimal(display_top, number_tasks);
	HAL_Delay(500);
	display_clear();
	
	HAL_UART_Receive_IT(&huart1, &rxByte, 1); /* start UART in interrupt mode */

#if !DEBUG_DEVELOP

	
#endif
	
#if DEBUG_DEVELOP

	while(1)
	{
		scheduler_run_tasks();
		if(true == rxPacketReady)
		{
//			for(uint8_t i = 0; i < UART_FIFO_SIZE; i++)
//			{
//				display_hex(display_top, rxFIFO[i]);
//				display_decimal(display_bottom, i + 1);
//				HAL_Delay(1000);
//			}
			display_hex(display_top, game_state.state);
			HAL_Delay(1000);
			display_hex(display_top, game_state.gb_score);
			HAL_Delay(1000);
			display_hex(display_top, game_state.opp_score);
			HAL_Delay(1000);
			display_hex(display_top, game_state.quarter);
			HAL_Delay(1000);
			display_hex(display_top, game_state.led_mode);
			HAL_Delay(1000);
			display_hex(display_top, game_state.opp_abbr[0]);
			HAL_Delay(1000);
			display_hex(display_top, game_state.opp_abbr[1]);
			HAL_Delay(1000);
			display_hex(display_top, game_state.opp_abbr[2]);
			HAL_Delay(1000);
			rxPacketReady = 0;
		}
//		display_led_toggle(rocket);
//		HAL_Delay(250);
	}
	
#endif
	
  while(1)
	{				
		/* monitor charging indicator */
		low_power_enable_flag = battery_get_charging_state();
		
		/* run scheduled tasks */
		scheduler_run_tasks();
		
		switch (system_state)
    {
    	case SWITCH_CLOSED: /* low-power/off position */
				
    		break;
    	case SWITCH_NORMAL:
					/* process new game info */
					if(true == rxPacketReady)
					{
						display_led_toggle(tear_drop); /* indicate that WiFi traffic is active */
						
						if(true == force_new_packet || 0 != memcmp(&game_state, &previous_game_state, sizeof(GameState_t)))
						{
							/* make a copy of the current game stats for next comparison */
							memcpy(&previous_game_state, &game_state, sizeof(GameState_t));
							force_new_packet = false;
							have_game_stats_changed = true;
						}
						else have_game_stats_changed = false;
						
						if(true == have_game_stats_changed)
						{
							if(game_state.flags & (1 << 1)) /* check for WiFi connection error */
							{
								rgb_pwm_set_duty(PWM_MAX, 0, 0);
								display_decimal(display_top, 99);
								display_decimal(display_bottom, 99);
							}
							else /* scoring packet arrived */
							{
								display_decimal(display_top, game_state.team_score);
								display_decimal(display_bottom, game_state.opp_score);
								display_group_fill(cycle, game_state.quarter);
								display_group_fill(arc_top, game_state.team_timeouts);
								display_group_fill(arc_bottom, game_state.opp_timeouts);
								if(game_state.state == FINAL)
								{
									if(game_state.team_score > game_state.opp_score)
										rgb_pwm_set_duty(0, PWM_MAX, 0);
									else if(game_state.team_score == game_state.opp_score)
										rgb_pwm_set_duty(PWM_MAX, PWM_MAX, 0);
									else rgb_pwm_set_duty(PWM_MAX, 0, 0);
									scheduler_reschedule_task(game_animation_task_id, TASK_DISABLED, DEFAULT_PRIORITY);
									display_led(rocket, 0);
									display_group(bar_bottom, 0);
									display_group(bar_top, 0);
								}
								else if(game_state.state == LIVE)
								{
									scheduler_reschedule_task(game_animation_task_id, TASK_DISABLED, DEFAULT_PRIORITY);
									display_led(rocket, 1);
									if(game_state.team_score > game_state.opp_score)
										rgb_pwm_set_duty(0, PWM_MAX, 0);
									else if(game_state.team_score == game_state.opp_score)
										rgb_pwm_set_duty(PWM_MAX, PWM_MAX, 0);
									else rgb_pwm_set_duty(PWM_MAX, 0, 0);
									if(1 == game_state.possession)
									{
										display_group_fill(bar_top, 2);
										display_group(bar_bottom, 0);
									}
									else if(2 == game_state.possession)
									{
										display_group_fill(bar_top, 0);
										display_group(bar_bottom, 2);
									}
									else
									{
										display_group_fill(bar_top, 0);
										display_group(bar_bottom, 0);									
									}
								}
								else if(game_state.state == PRE_GAME)
								{
									scheduler_reschedule_task(game_animation_task_id, 1250, DEFAULT_PRIORITY);
									rgb_pwm_set_duty(0, 0, PWM_MAX);
									display_group(bar_bottom, 0);
									display_group(bar_top, 0);
								}
							}
						}
						rxPacketReady = false;
					}
    		break;
    	case SWITCH_PULSE: /* charging mode */
				
			
    		break;
    	default:
    		break;
    }

		
#if SLEEP_ENABLED
		/* put system in low power if inactive for a period of time */
		if(HAL_GetTick() > inactivity_timestamp + INACTIVITY_TIMEOUT)
		{
			ui_enter_low_power(low_power_enable_flag, false); /* enter low power without fade-out (just shut down) */
			
			/* restart after wake-up */
			ui_wakeup();
			inactivity_timestamp = HAL_GetTick();
		}
#endif
	}	
}

/**
  * @brief  System Clock Configuration
  * @param  None
  * @retval None
	*
	*	djjw ... from Puya code examples - mostly defaults, changed HSI calibration to 24MHz (sets HSI to 24MHz)
	*
  */
void APP_SystemClockConfig(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /* Oscillator Configuration */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_LSI | RCC_OSCILLATORTYPE_LSE; /* Select oscillators HSE, HSI, LSI, LSE */
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;                          /* Enable HSI */
#if defined(RCC_HSIDIV_SUPPORT)
  RCC_OscInitStruct.HSIDiv = RCC_HSI_DIV1;                          /* HSI not divided */
#endif
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_24MHz; /* Configure HSI clock as 8MHz ... djjw changed to 24MHz */
  RCC_OscInitStruct.HSEState = RCC_HSE_OFF;                         /* Disable HSE */
  /*RCC_OscInitStruct.HSEFreq = RCC_HSE_16_32MHz;*/
  RCC_OscInitStruct.LSIState = RCC_LSI_OFF;                         /* Disable LSI */
  RCC_OscInitStruct.LSEState = RCC_LSE_OFF;                         /* Disable LSE */
  /*RCC_OscInitStruct.LSEDriver = RCC_LSEDRIVE_MEDIUM;*/
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_OFF;                     /* Disable PLL */
  /*RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSI;*/          /* Select HSI as PLL source */
  /* Configure oscillators */
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    APP_ErrorHandler();
  }

  /* Clock source configuration */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1; /* Select clock types HCLK, SYSCLK, PCLK1 */
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSISYS; /* Select HSISYS as the system clock */
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;     /* AHB clock not divide */
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;      /* APB clock not divided */
  /* Configure clock source */
  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    APP_ErrorHandler();
  }	
}

/**
  * @brief  GPIO Config
  * @param  None
  * @retval None
	*
	*	djjw ... mapping Geek Bar Pulse PCB to GPIOs
	*				-> (https://github.com/schlae/VapeRE/tree/main/BD0027
	*
	*	copied from PUYA SDK example
	*
  */
static void GPIO_Init(void)
{	
	/* enable GPIO port clock(s) */
	__HAL_RCC_GPIOA_CLK_ENABLE();
	__HAL_RCC_GPIOF_CLK_ENABLE();
	
	/* declare an init structure */
	GPIO_InitTypeDef GPIO_InitStruct = {0};
	
	/* initialize GPIO Port A MOSFET Coil Drive pin as output */
	GPIO_InitStruct.Pin = GPIO_PIN_1;
	GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
	GPIO_InitStruct.Pull = GPIO_PULLUP;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, 1);
	
	/* initialize GPIO Port F LED pin as output */
	GPIO_InitStruct.Pin = GPIO_PIN_2;
	GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
	GPIO_InitStruct.Pull = GPIO_PULLUP;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(GPIOF, &GPIO_InitStruct);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
	static uint8_t byteIndex = 0;
	static bool packetStarted = false;
	if (huart->Instance == USART1)
	{
		if(0xAA == rxByte)
		{
			byteIndex = 0;
			rxFIFO[byteIndex++] = rxByte;
		}
		else if(1 == byteIndex)
		{
			if(0x55 == rxByte)
			{
				rxFIFO[byteIndex++] = rxByte;
				packetStarted = true;
			}
			else byteIndex = (rxByte == 0xAA) ? 1 : 0; // Handle back-to-back 0xAA
		}
		else if(true == packetStarted)
		{
			rxFIFO[byteIndex++] = rxByte;
			if(byteIndex >= UART_FIFO_SIZE)
			{
				// Verify XOR checksum (bytes 2..10)
				uint8_t xsum = 0;
				for (uint8_t i = 2; i <= 10; i++)
				{
						xsum ^= rxFIFO[i];
				}
				if(xsum == rxFIFO[11])
				{
					game_state.state				= rxFIFO[2];
					game_state.team_score			= rxFIFO[3];
					game_state.opp_score		= rxFIFO[4];
					game_state.quarter			= rxFIFO[5];
					game_state.opp_abbr[0]	= (char)rxFIFO[6];
					game_state.opp_abbr[1]	= (char)rxFIFO[7];
					game_state.opp_abbr[2]	= (char)rxFIFO[8];
					game_state.opp_abbr[3]	= '\0';
					game_state.led_mode			= rxFIFO[9];
					game_state.flags				= rxFIFO[10];
					game_state.team_timeouts	= (rxFIFO[10] >> 2) & 0x03;
					game_state.opp_timeouts	= (rxFIFO[10] >> 4) & 0x03;
					game_state.possession		= (rxFIFO[10] >> 6) & 0x03; // 0=None, 1=GB, 2=Opp
					
					rxPacketReady = true;
					packetStarted = false;					
				}
			}
		}
		HAL_UART_Receive_IT(&huart1, &rxByte, 1); /* restart UART Rx interrupt */
	}
}

/**
  * @brief  This function is executed in case of error occurrence.
  * @param  None
  * @retval None
  */
void APP_ErrorHandler(void)
{
  /* Infinite loop */
  while (1)
  {
  }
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
  /* User can add his own implementation to report the file name and line number,
     for example: printf("Wrong parameters value: file %s on line %d\r\n", file, line)  */
  /* Infinite loop */
  while (1)
  {
  }
}
#endif /* USE_FULL_ASSERT */

/************************ (C) COPYRIGHT Puya *****END OF FILE******************/
