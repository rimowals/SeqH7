/*
 * seq_app.h - STM32 glue for the sequencer core (Appli project).
 */
#ifndef SEQ_APP_H
#define SEQ_APP_H

#include "main.h"

/* Call once in main(), in USER CODE BEGIN 2, after MX_..._Init(). */
void seq_app_init(void);

/* Call in the main loop (USER CODE BEGIN 3): button, LEDs (app_poll). */
void seq_app_poll(void);

/* Call from HAL_TIM_PeriodElapsedCallback if main.c already defines it
 * (it does when the HAL time base uses a timer). See SEQ_APP_OWNS_TIM_CB. */
void seq_app_tim_elapsed(TIM_HandleTypeDef *htim);

#endif /* SEQ_APP_H */
