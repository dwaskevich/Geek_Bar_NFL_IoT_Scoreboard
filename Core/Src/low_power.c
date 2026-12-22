/*
 * low_power.c
 *
 *  Created:	12-Nov-2026
 *  Author:		David Waskevich
 *
 *  Description: 
 *
 *	Update 12-Nov-2026:
 *			- created file
 *  
 */

#include <stdbool.h>
#include "main.h"
#include "low_power.h"
#include "gpio_defines.h"
#include "display.h"
#include "leds.h"
#include "slide_switch.h"
#include "uart.h"
#include "rgb_pwm.h"

extern UART_HandleTypeDef huart1;
extern uint8_t rxByte;
extern uint8_t previousChecksum;

/**
  * @brief  Low power stop mode
  * @param  None
  * @retval None
	*
	*	djjw ... prepares system for and enters low power stop.
	*
  */
void enter_low_power(void)
{	
	GPIO_InitTypeDef GPIO_InitStruct = {0};
	
	/* shut down UART and make sure rx gpio doesn't back power wifi module */
	// 1. Wait for any in-flight transmission to finish, then disable UART & IRQ
	while (__HAL_UART_GET_FLAG(&huart1, UART_FLAG_TC) == RESET) {}
	previousChecksum = 0;
	HAL_NVIC_DisableIRQ(USART1_IRQn);
	__HAL_UART_DISABLE(&huart1);
		
	// 2. switch RX pin to Analog (High-Z, zero leakage)
	GPIO_InitStruct.Pin  = GPIO_PIN_3;
	GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
	GPIO_InitStruct.Pull = GPIO_NOPULL;
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	
	__HAL_RCC_USART1_CLK_DISABLE();
	
	HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, 1); /* turn off coil mosfet to power off wifi module */
	
	slide_switch_config(CONFIG_INTERRUPT); /* reconfigure slide switch input for wakeup interrupt */
		
	rgb_pwm_set_duty(0, 0, 0);

	/* stop RGB PWM channels and disable timer clock */
	HAL_TIM_PWM_Stop(&htim3, RED_CHANNEL);
	HAL_TIM_PWM_Stop(&htim3, GREEN_CHANNEL);
	HAL_TIM_PWM_Stop(&htim3, BLUE_CHANNEL);
	__HAL_RCC_TIM3_CLK_DISABLE();
	
	display_cathodes_off(); /* turn off all display cathodes */
		
	/* put GPIO in low-power state (analog is best choice to avoid leakage current) */
	
	/* GPIOA */
	GPIO_InitStruct.Pin = GPIO_PIN_2 | GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_15;
	GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
	GPIO_InitStruct.Pull = GPIO_NOPULL;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
	
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	
	/* GPIOB */
	GPIO_InitStruct.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8;
	GPIO_InitStruct.Mode = GPIO_MODE_ANALOG;
	GPIO_InitStruct.Pull = GPIO_NOPULL;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
	
	HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
	
	/* stop TIM16 timer and suspend SysTick */
	HAL_TIM_Base_Stop_IT(&htim16);
	HAL_SuspendTick();
	
	/* Enter STOP mode with interrupt wakeup */
	HAL_PWR_EnterSTOPMode(PWR_LOWPOWERREGULATOR_ON, PWR_STOPENTRY_WFI);
	
	/* exit from stop ... reconfigure clocks and gpio, restart timer and SysTick */
	APP_SystemClockConfig();
	
	slide_switch_config(CONFIG_ADC); /* restore slide switch function to ADC input */
	
	/* return GPIO Port A LED pins to outputs */
	GPIO_InitStruct.Pin = GPIO_PIN_8 | GPIO_PIN_9 | GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_15;
	GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
	GPIO_InitStruct.Pull = GPIO_PULLUP;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	
	/* return GPIO Port B LED pins to outputs */
	GPIO_InitStruct.Pin = GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2 | GPIO_PIN_3 | GPIO_PIN_4 | GPIO_PIN_5 | GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_8;
	GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
	GPIO_InitStruct.Pull = GPIO_PULLUP;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
	
	/* Enable TIM3 clock */
	__HAL_RCC_TIM3_CLK_ENABLE();
	HAL_TIM_PWM_Start(&htim3, RED_CHANNEL);
	HAL_TIM_PWM_Start(&htim3, GREEN_CHANNEL);
	HAL_TIM_PWM_Start(&htim3, BLUE_CHANNEL);
 
	GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;        /* Alternate function mode */
	GPIO_InitStruct.Pull = GPIO_NOPULL;            /* No Pull-up */
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_HIGH;
	
	/*Initialize GPIO PA2 (Channel 1) - Blue */
	GPIO_InitStruct.Pin = BLUE_PIN;
	GPIO_InitStruct.Alternate = GPIO_AF13_TIM3;
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	/*Initialize GPIO PA4 (Channel 3) - Green */
	GPIO_InitStruct.Pin = GREEN_PIN;
	GPIO_InitStruct.Alternate = GPIO_AF13_TIM3;
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	/*Initialize GPIO PA5 (Channel 2) - Red */
	GPIO_InitStruct.Pin = RED_PIN;
	GPIO_InitStruct.Alternate = GPIO_AF13_TIM3;
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	
	/* Enable clock */
	__HAL_RCC_USART1_CLK_ENABLE();
	__HAL_RCC_GPIOA_CLK_ENABLE();

	/**USART1 pin configuration (RX-only from ESP-12F WiFi module)
		PA3     ------> USART1_RX (AF1)
		*/
	GPIO_InitStruct.Pin = GPIO_PIN_3;
	GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
	GPIO_InitStruct.Pull = GPIO_PULLUP;
	GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	GPIO_InitStruct.Alternate = GPIO_AF1_USART1;
	HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);
	
	__HAL_UART_ENABLE(&huart1);

	/* Enable NVIC */
	HAL_NVIC_SetPriority(USART1_IRQn, 0, 1);
	HAL_NVIC_EnableIRQ(USART1_IRQn);
	
	HAL_UART_Receive_IT(&huart1, &rxByte, 1); /* start UART in interrupt mode */
	
	HAL_GPIO_WritePin(GPIOA, GPIO_PIN_1, 0);
	HAL_Delay(500);
	display_led_toggle(bar_top_left);
	display_led_toggle(bar_top_right);
	
	HAL_ResumeTick();
	HAL_TIM_Base_Start_IT(&htim16);
}