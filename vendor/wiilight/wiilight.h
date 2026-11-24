#ifndef WIILIGHT_H
#define WIILIGHT_H

#ifdef __cplusplus
extern "C" {
#endif

void WIILIGHT_Init(void);
void WIILIGHT_TurnOn(void);
void WIILIGHT_TurnOff(void);
void WIILIGHT_Toggle(void);
int  WIILIGHT_SetLevel(int level);   /* 0..255, software PWM */
int  WIILIGHT_GetLevel(void);
int  WIILIGHT_IsOn(void);

#ifdef __cplusplus
}
#endif

#endif /* WIILIGHT_H */