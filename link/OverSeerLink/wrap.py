# Lets the linker send these calls of the app through OverSeerLink.cpp. The app's code stays as it is.
from SCons.Script import DefaultEnvironment

CALLS = [
    "_Z5setupv",                                 # setup()
    "_Z4loopv",                                  # loop()
    "delay",
    "_ZN8TFT_eSPI4initEh",                       # TFT_eSPI::init(uint8_t)
    "_ZN8TFT_eSPI5beginEh",                      # TFT_eSPI::begin(uint8_t)
    "_ZN8TFT_eSPI8getTouchEPtS0_t",              # TFT_eSPI::getTouch(uint16_t *, uint16_t *, uint16_t)
    "_ZN11Arduino_TFT5beginEi",                   # Arduino_TFT::begin(int32_t)
    "_ZN19XPT2046_Touchscreen7touchedEv",        # XPT2046_Touchscreen::touched()
    "_ZN19XPT2046_Touchscreen11tirqTouchedEv",   # XPT2046_Touchscreen::tirqTouched()
    "_ZN19XPT2046_Touchscreen8getPointEv",       # XPT2046_Touchscreen::getPoint()
]
DefaultEnvironment().Append(LINKFLAGS=["-Wl,--wrap=" + c for c in CALLS])
