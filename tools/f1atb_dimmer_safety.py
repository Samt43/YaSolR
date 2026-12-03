from pathlib import Path


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Unexpected MycilaDimmer source: {old[:80]!r}")
    return source.replace(old, new, 1)


def patch_header(source):
    marker = "// YaSolR F1ATB synchronization interlock"
    if marker in source:
        return source
    source = replace_once(
        source,
        "      static void onZeroCross(int16_t delayUntilZero, void* args);\n",
        "      static void onZeroCross(int16_t delayUntilZero, void* args);\n"
        "#ifdef YASOLR_F1ATB_ESPNOW\n"
        f"      {marker}\n"
        "      static void setZeroCrossReady(bool ready);\n"
        "#endif\n",
    )
    source = replace_once(
        source,
        "      bool _apply() override {\n",
        "#ifdef YASOLR_F1ATB_ESPNOW\n"
        "      bool _apply() override;\n"
        "#else\n"
        "      bool _apply() override {\n",
    )
    return replace_once(
        source,
        "    private:\n      gpio_num_t _pin",
        "#endif\n\n    private:\n      gpio_num_t _pin",
    )


def patch_source(source):
    marker = "// YaSolR F1ATB synchronization interlock"
    if marker in source:
        return source
    insertion = r'''
#ifdef YASOLR_F1ATB_ESPNOW
// YaSolR F1ATB synchronization interlock
#ifdef MYCILA_DIMMER_NO_LOCK
#error F1ATB phase control requires the dimmer lock
#endif
static bool zeroCrossReady = false;

bool Mycila::ThyristorDimmer::_apply() {
  const float duty = getDutyCycleFire();
  portENTER_CRITICAL_SAFE(&dimmers_spinlock);
  if (!isOnline() || _dutyCycle == 0 || duty == 0) {
    _delay = UINT16_MAX;
    alarm_count = UINT16_MAX;
    if (GPIO_IS_VALID_OUTPUT_GPIO(_pin))
      gpio_ll_set_level(&GPIO, _pin, LOW);
  } else if (duty == 1) {
    _delay = 0;
  } else {
    _delay = (1.0f - duty) * static_cast<float>(_semiPeriod);
  }
  portEXIT_CRITICAL_SAFE(&dimmers_spinlock);
  return _enabled;
}

void ARDUINO_ISR_ATTR Mycila::ThyristorDimmer::setZeroCrossReady(bool ready) {
  portENTER_CRITICAL_SAFE(&dimmers_spinlock);
  zeroCrossReady = ready;
  if (!ready) {
    for (RegisteredDimmer* current = dimmers; current; current = current->next) {
      current->dimmer->alarm_count = UINT16_MAX;
      gpio_ll_set_level(&GPIO, current->dimmer->_pin, LOW);
    }
  }
  portEXIT_CRITICAL_SAFE(&dimmers_spinlock);
}
#endif

'''
    source = replace_once(
        source,
        "bool Mycila::ThyristorDimmer::begin() {",
        insertion + "bool Mycila::ThyristorDimmer::begin() {",
    )
    old = "  // go through all registered dimmers to prepare the next firing\n"
    new = (
        "#ifdef YASOLR_F1ATB_ESPNOW\n"
        "  if (!zeroCrossReady) {\n"
        "    portEXIT_CRITICAL_SAFE(&dimmers_spinlock);\n"
        "    return;\n"
        "  }\n"
        "#endif\n\n" + old
    )
    return replace_once(source, old, new)


def patch_pulse_source(source):
    marker = "// YaSolR F1ATB zero-cross timeout interlock"
    include = "#ifdef YASOLR_F1ATB_ESPNOW\n#include \"../../MycilaDimmer/src/MycilaDimmerThyristor.h\"\n#endif\n"
    if include not in source:
        source = replace_once(
            source,
            '#include "MycilaPulseAnalyzer.h"\n',
            '#include "MycilaPulseAnalyzer.h"\n' + include,
        )
    if marker not in source:
        source = replace_once(
            source,
            "  instance->_shift = 0;\n\n  instance->_period = 0;",
            "  instance->_shift = 0;\n\n"
            f"  {marker}\n"
            "  Mycila::ThyristorDimmer::setZeroCrossReady(false);\n\n"
            "  instance->_period = 0;",
        )
    return source


if "Import" in globals():
    Import("env")

    library = Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env["PIOENV"] / "MycilaDimmer" / "src"
    for name, patch in (("MycilaDimmerThyristor.h", patch_header), ("MycilaDimmerThyristor.cpp", patch_source)):
        path = library / name
        source = path.read_text(encoding="utf-8")
        patched = patch(source)
        if patched != source:
            path.write_text(patched, encoding="utf-8")

    pulse_source = Path(env.subst("$PROJECT_LIBDEPS_DIR")) / env["PIOENV"] / "MycilaPulseAnalyzer" / "src" / "MycilaPulseAnalyzer.cpp"
    source = pulse_source.read_text(encoding="utf-8")
    patched = patch_pulse_source(source)
    if patched != source:
        pulse_source.write_text(patched, encoding="utf-8")
