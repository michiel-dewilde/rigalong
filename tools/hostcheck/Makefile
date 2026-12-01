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
# amsynth's DSP only: the voice allocator and what it renders with, and freeverb
# (the `amsynth` target in CMakeLists.txt). Its core/ is mirrored to amsynth-src/core.
AMSYNTH_FLAGS := -I$(W)/amsynth-src -I$(W)/amsynth-external
AMSYNTH := $(addprefix $(W)/amsynth-src/core/synth/,VoiceAllocationUnit.cpp VoiceBoard.cpp Oscillator.cpp   LowPassFilter.cpp ADSR.cpp Distortion.cpp SoftLimiter.cpp TuningMap.cpp Parameter.cpp Preset.cpp)   $(addprefix $(W)/amsynth-external/freeverb/,revmodel.cpp allpass.cpp comb.cpp)

# Aeolus' synthesis sources as they are, and our engine beside them (the `aeolus` target).
AEOLUS_FLAGS := -I$(W)/aeolus-src -I$(W)/aeolus
AEOLUS := $(addprefix $(W)/aeolus-src/,addsynth.cc rankwave.cc division.cc asection.cc reverb.cc scales.cc exp2ap.cc rngen.cc)   $(W)/aeolus/AeolusEngine.cpp
$(O)/aeolus-src/%.o: $(W)/aeolus-src/%.cc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AEOLUS_FLAGS) -c $< -o $@
$(O)/aeolus/%.o: $(W)/aeolus/%.cpp $(W)/aeolus/AeolusInstrument.inc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AEOLUS_FLAGS) -c $< -o $@

obj = $(patsubst $(W)/%.cc,$(O)/%.o,$(patsubst $(W)/%.cpp,$(O)/%.o,$(1)))
$(O)/obxf/ObxfEngine.o: $(W)/obxf/ObxfEngine.cpp $(W)/obxf/ObxfParams.inc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(OBXF_FLAGS) -c $< -o $@
$(O)/amsynth-src/%.o: $(W)/amsynth-src/%.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AMSYNTH_FLAGS) -c $< -o $@
$(O)/amsynth-external/%.o: $(W)/amsynth-external/%.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AMSYNTH_FLAGS) -c $< -o $@
$(O)/graph/AmsynthNode.o: $(W)/graph/AmsynthNode.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AMSYNTH_FLAGS) -c $< -o $@
$(O)/host/amsynth_check.o: $(W)/host/amsynth_check.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) $(AMSYNTH_FLAGS) -c $< -o $@
$(O)/%.o: $(W)/%.cc ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) -c $< -o $@
$(O)/%.o: $(W)/%.cpp ; @mkdir -p $(dir $@); $(CXX) $(CXXFLAGS) -c $< -o $@

$(W)/rings: $(call obj,$(W)/host/rings_check.cpp $(W)/graph/RingsNode.cpp $(RINGS) $(STM)) ; $(CXX) $^ -o $@
$(W)/calibrate: $(call obj,$(W)/host/calibrate.cpp $(W)/graph/PlaitsNode.cpp $(W)/graph/RingsNode.cpp $(RINGS) $(PLAITS) $(STM)) ; $(CXX) $^ -o $@
$(W)/obxf_check: $(call obj,$(W)/host/obxf_check.cpp $(W)/graph/ObxfNode.cpp) $(O)/obxf/ObxfEngine.o ; $(CXX) $^ -o $@
$(W)/amsynth_check: $(call obj,$(W)/host/amsynth_check.cpp $(W)/graph/AmsynthNode.cpp $(AMSYNTH)) ; $(CXX) $^ -o $@
amsynth: $(W)/amsynth_check
$(W)/aeolus_check: $(call obj,$(W)/host/aeolus_check.cpp $(W)/graph/AeolusNode.cpp $(AEOLUS)) ; $(CXX) $^ -o $@ -lpthread
aeolus: $(W)/aeolus_check
rings: $(W)/rings
calibrate: $(W)/calibrate
obxf: $(W)/obxf_check
.PHONY: rings calibrate obxf amsynth aeolus
