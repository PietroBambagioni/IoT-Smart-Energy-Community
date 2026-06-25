/* model.h - classificatore ML di bordo (Fase 3.6).
 * Generato da ml/export_model.py via emlearn (come LAB 02 Vallati) - NON modificare a mano.
 * Dataset: Ausgrid Solar home electricity data (CC BY 3.0 AU).
 * Modello: DecisionTree max_depth=4; feature ['lag1', 'lag48', 'roll6', 'hour'] (in QUEST'ordine).
 * Accuratezza test: albero=0.855 (baseline lag48=0.851).
 * Inferenza: int32_t energy_model_predict(const float *features, int32_t n)
 *   -> 0=surplus, 1=neutro, 2=deficit.
 */



    // !!! This file is generated using emlearn !!!

    #include <stdint.h>
    

static inline int32_t energy_model_tree_0(const float *features, int32_t features_length) {
          if (features[0] < -0.124500f) {
              if (features[0] < -0.332500f) {
                  if (features[3] < 15.500000f) {
                      if (features[0] < -0.857500f) {
                          return 0;
                      } else {
                          return 0;
                      }
                  } else {
                      if (features[1] < -0.114500f) {
                          return 0;
                      } else {
                          return 0;
                      }
                  }
              } else {
                  if (features[3] < 15.500000f) {
                      if (features[0] < -0.206500f) {
                          return 0;
                      } else {
                          return 0;
                      }
                  } else {
                      if (features[1] < -0.082500f) {
                          return 1;
                      } else {
                          return 1;
                      }
                  }
              }
          } else {
              if (features[0] < 0.065500f) {
                  if (features[1] < -0.078500f) {
                      if (features[0] < -0.047500f) {
                          return 1;
                      } else {
                          return 1;
                      }
                  } else {
                      if (features[0] < 0.053500f) {
                          return 1;
                      } else {
                          return 1;
                      }
                  }
              } else {
                  if (features[1] < 0.052500f) {
                      if (features[0] < 0.320500f) {
                          return 1;
                      } else {
                          return 2;
                      }
                  } else {
                      if (features[3] < 16.500000f) {
                          return 2;
                      } else {
                          return 2;
                      }
                  }
              }
          }
        }
        

int32_t energy_model_predict(const float *features, int32_t features_length) {

        int32_t votes[3] = {0,};
        int32_t _class = -1;

        _class = energy_model_tree_0(features, features_length); votes[_class] += 1;
    
        int32_t most_voted_class = -1;
        int32_t most_voted_votes = 0;
        for (int32_t i=0; i<3; i++) {

            if (votes[i] > most_voted_votes) {
                most_voted_class = i;
                most_voted_votes = votes[i];
            }
        }
        return most_voted_class;
    }
    

int energy_model_predict_proba(const float *features, int32_t features_length, float *out, int out_length) {

        int32_t _class = -1;

        for (int i=0; i<out_length; i++) {
            out[i] = 0.0f;
        }

        _class = energy_model_tree_0(features, features_length); out[_class] += 1.0f;
    
        // compute mean
        for (int i=0; i<out_length; i++) {
            out[i] = out[i] / 1;
        }
        return 0;
    }
    