#include "Button.h"

void Button::gather()
{
  const int raw = digitalRead(pin);
  const unsigned long now = millis();

  // every transition restarts the debounce window, so bouncing edges are
  // ignored and only a level that is stable for debounce_time is accepted
  if( raw != raw_state ) {
    raw_state = raw;
    raw_changed_at = now;
    return;
  }

  if( now - raw_changed_at < debounce_time ) {
    return;
  }

  const STATE pin_data = ( raw == pressed_level() ) ? STATE_PRESSED : STATE_NOT_PRESSED;

  if( state != pin_data ) {
    state = pin_data;
    state_changed = true;
  }
}
