#pragma once

/** Charge mode (see charge.c). Does not return: it restarts on G0 or goes to deep sleep. */
void charge_mode(void);
