# Built by run.sh, in WSL's ~/rig mirror; not meant to be run from the repository.
W := $(HOME)/rig
CXXFLAGS := -pipe -std=c++20 -O2 -msse4.2 -DTEST=1 -w -I$(W)/host/stub -I$(W)/engine-include -I$(W)/graph -I$(W) \
  -I$(W)/surge-eurorack -I$(W)/eurorack -isystem $(W)/sst-basic-blocks -isystem $(W)/simde
O := $(W)/obj
# Surge's stmlib, the only one in the app (see the `rings` target in CMakeLists.txt).
STM := $(W)/surge-eurorack/stmlib/dsp/units.cc $(W)/surge-eurorack/stmlib/dsp/atan.cc $(W)/surge-eurorack/stmlib/utils/random.cc
RINGS := $(addprefix $(W)/eurorack/rings/,dsp/part.cc dsp/resonator.cc dsp/string.cc dsp/fm_voice.cc resources.cc)
# Surge's list: the DSP and the tables, never the firmware (settings, ui, drivers).
PLAITS := $(shell find $(W)/surge-eurorack/plaits/dsp -name '*.cc') $(W)/surge-eurorack/plaits/resources.cc
# OB-Xf's engine sees the JUCE shim FIRST, then OB-Xf's own src and src/core (for <Constants.h>),
# then Dexed's MTS-ESP stub -- the order the `obxf` target has in CMakeLists.txt.
OBXF_FLAGS := -I$(W)/obxf/shim -I$(W)/obxf-src -I$(W)/obxf-src/core -I$(W)/mts

obj = $(patsubst $(W)/%.cc,$(O)/%.o,$(patsubst $(W)/%.cpp,$(O)/%.o,$(1)))
$(O)/obxf/ObxfEngine.o: $(W)/obxf/ObxfEngine.cpp $(W)/obxf/ObxfParams.inc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(OBXF_FLAGS) -c $< -o $@
$(O)/%.o: $(W)/%.cc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) -c $< -o $@
$(O)/%.o: $(W)/%.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) -c $< -o $@

$(W)/rings: $(call obj,$(W)/host/rings_check.cpp $(W)/graph/RingsNode.cpp $(RINGS) $(STM)) ; $(CXX) $^ -o $@
$(W)/calibrate: $(call obj,$(W)/host/calibrate.cpp $(W)/graph/PlaitsNode.cpp $(W)/graph/RingsNode.cpp $(RINGS) $(PLAITS) $(STM)) ; $(CXX) $^ -o $@
$(W)/obxf_check: $(call obj,$(W)/host/obxf_check.cpp $(W)/graph/ObxfNode.cpp) $(O)/obxf/ObxfEngine.o ; $(CXX) $^ -o $@
rings: $(W)/rings
calibrate: $(W)/calibrate
obxf: $(W)/obxf_check
.PHONY: rings calibrate obxf
