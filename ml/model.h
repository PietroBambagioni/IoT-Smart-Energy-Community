/*
 * model.h — classificatore ML di bordo (Fase 3.6).
 * Generato da ml/export_model.py — NON modificare a mano.
 * Dataset: Ausgrid Solar home electricity data (CC BY 3.0 AU).
 * Albero: max_depth=4, feature=['lag1', 'lag48', 'roll6', 'hour'], eps=0.05 kWh.
 * Split temporale: train<2012-07-01 / test>=2012-07-01.
 * Accuratezza test: albero=0.818 (baseline lag48=0.797).
 * Convenzione segno: net=cons-gen (<0 surplus, >0 deficit).
 */
#ifndef MODEL_H
#define MODEL_H

#define CLS_SURPLUS 0
#define CLS_NEUTRO  1
#define CLS_DEFICIT 2

/* Classifica la classe net del prossimo slot dalle feature di bordo.
 * lag1  = net dello slot precedente (kWh)
 * lag48 = net dello stesso slot di ieri (48 slot semiorari fa)
 * roll6 = media del net degli ultimi 6 slot (3h)
 * hour  = ora del giorno [0..23] dello slot da prevedere */
static inline int
predict_class(float lag1, float lag48, float roll6, int hour)
{
  (void)roll6;
  if(lag1 <= -0.069500f) {
    if(lag1 <= -0.165500f) {
      return CLS_SURPLUS;
    } else {
      if(hour <= 14.500000f) {
        return CLS_SURPLUS;
      } else {
        return CLS_NEUTRO;
      }
    }
  } else {
    if(lag1 <= 0.059500f) {
      return CLS_NEUTRO;
    } else {
      if(lag48 <= 0.049500f) {
        if(lag1 <= 0.433500f) {
          return CLS_NEUTRO;
        } else {
          return CLS_DEFICIT;
        }
      } else {
        return CLS_DEFICIT;
      }
    }
  }
}

/* Stringa di classe per la telemetria (§4.1: campo "cls"). */
static inline const char *
class_name(int cls)
{
  switch(cls) {
  case CLS_SURPLUS: return "surplus";
  case CLS_DEFICIT: return "deficit";
  default:          return "neutro";
  }
}

#endif /* MODEL_H */
