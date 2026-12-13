#ifndef BUTTON_H
#define BUTTON_H

class Button
{
  enum STATE {
    STATE_NOT_PRESSED = 0,
    STATE_PRESSED 
  };

  STATE state = STATE_NOT_PRESSED;
  bool state_changed = false;
  int  pin;
  int  raw_state = -1;
  unsigned long raw_changed_at = 0;
  static constexpr const unsigned long debounce_time = 30;
  bool inverted = false;

  int pressed_level() const { return inverted ? LOW : HIGH; }

public:

  Button( int pin_ )
  : pin( pin_ )
  {}

  int get_pin() const { return pin; }

  virtual void gather();

  bool did_button_changed_state() const {
    return state_changed;
  }

  bool was_button_pressed() const {
    if( state == STATE_PRESSED ) {
      return true;
    }

    return false;
  }

  void reset() {
    state_changed = false;
  }

  void set_inverted( bool is_inverted ) {
    inverted = is_inverted;
  }
};
#endif