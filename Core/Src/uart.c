/*
 * uart.c
 *
 *  Created:	21-Dec-2026
 *  Author:		David Waskevich
 *
 *  Description: 
 *
 *	Update 21-Dec-2026:
 *			- created file
 *  
 */
 
#include "uart.h"
#include "main.h"

UART_HandleTypeDef huart1;
 
/**
	* @brief  USART1 Config
	* @param  None
	* @retval None
	*
	*	djjw ... 
	*
	*	copied from PUYA SDK example
	*
	*	djjw - note -> UART_RX pin configured in py32f0xx_hal_msp.c
	*
	*/
void uart_init(void)
{	
	huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    APP_ErrorHandler();
  }
}
