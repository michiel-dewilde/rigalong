package com.rigalong

import android.media.midi.MidiDevice

/**
 * Thin JNI surface. Nothing here blocks, and nothing here is called from the
 * audio thread -- the audio thread lives entirely in C++.
 */
object NativeBridge {

    init {
        System.loadLibrary("rigalong")
    }

    const val DEVICE_UNSPECIFIED = 0

    /** Reported as the device id while the direct-USB sink is live. */
    const val DEVICE_USB_DIRECT = -2

    external fun nativeStart(deviceId: Int, bufferBursts: Int): Boolean
    external fun nativeStop()
    external fun nativeOpenMidi(device: MidiDevice, portIndex: Int): Boolean
    external fun nativeCloseMidi()
    /** Whether the native AMidi port is actually open. False after an unplug. */
    external fun nativeMidiOpen(): Boolean
    external fun nativePanic()

    /** Underrun concealment on/off, for judging it by ear against its absence. */
    external fun nativeSetConcealment(on: Boolean)

    /** CLEAR_FEATURE(ENDPOINT_HALT) on both streaming endpoints. */
    external fun nativeUsbClearHalt(fd: Int, raw: ByteArray): Boolean

    /** The output device whose AAudio callback thread hosts the USB reap loop; 0 = own thread. */
    external fun nativeSetUsbHostDevice(id: Int)

    external fun nativeResetPeaks()
    external fun nativeTestNote(note: Int, velocity: Int)
    /** A controller as if it had arrived over MIDI (tests). */
    external fun nativeTestControl(cc: Int, value: Int)
    /**
     * Controller maps (AudioEngine::setControlMaps), as parallel arrays: a
     * controller moves a node's parameter over [min, max], on the render
     * thread, picking up first. Replaces the maps in force.
     */
    external fun nativeSetControlMaps(ccs: IntArray, nodes: IntArray, params: IntArray, mins: FloatArray,
                                      maxs: FloatArray, integers: BooleanArray)
    external fun nativeControlLearn(on: Boolean)
    /** The controller that arrived while learning, or -1. */
    external fun nativeTakeLearnedControl(): Int
    /** The same for a key: the next note played, or -1. */
    external fun nativeNoteLearn(on: Boolean)
    external fun nativeTakeLearnedNote(): Int
    /** Bit k: map k moved its parameter since the last call. */
    external fun nativeTakeMovedControls(): Long
    external fun nativeGetStats(): FloatArray
    /** The name of each figure in [nativeGetStats], in its order. */
    external fun nativeStatNames(): Array<String>

    /**
     * EXCLUSIVE (true, the default) or SHARED for the NEXT stream open.
     *
     * Exists to make the sharing mode testable on the rig rather than
     * arguable: EXCLUSIVE + MMAP is the one unusual thing this project asks
     * of the audio stack, and it is a suspect whenever the USB path misbehaves.
     */
    external fun nativeSetExclusive(exclusive: Boolean)

    /** Render-ring depth in ms; 0 restores the burst-derived default. */
    external fun nativeSetFillMs(ms: Int)
    /** The render thread: nice (0 leaves it), CPUs ("" leaves, "all"), on a borrowed SCHED_FIFO thread (1/0, -1 leaves; next stream start). */
    external fun nativeSetRenderScheduling(nice: Int, cpus: String, fifo: Int)
    /** The real-time render rescue on or off, from the next stream start. */
    external fun nativeSetRenderRescue(on: Boolean)
    /** How low the ring runs, in percent of its floor, before the rescue steps in. */
    external fun nativeSetRenderRescueAt(percent: Int)
    /** Blocks the rescue stepped in for since the stream started. */
    external fun nativeRenderRescues(): Long
    /** The USB reap thread's CPUs ("all": all). */
    external fun nativeSetReapCpus(cpus: String)

    /** The rate the chosen device declares, from AudioDeviceInfo. 0 = let AAudio pick. */
    external fun nativeSetPreferredRate(rate: Int)

    /** Oboe AudioFormat: 1 = I16, 2 = Float, 3 = I24, 4 = I32. 0 = let Oboe pick. */
    external fun nativeSetPreferredFormat(format: Int)

    /** Opens an input stream on the tablet's microphone for the latency probe. Needs RECORD_AUDIO. */
    external fun nativeEnableInput(deviceId: Int): Boolean
    external fun nativeStartLatencyProbe()
    external fun nativeStressChord(count: Int)
    external fun nativeLogProfile()

    // The engines' own content. Their PARAMETERS go through the node calls
    // below, by name; these are what a preset is picked and loaded by.

    /** Loads an SFZ file into the first sfizz on the background loader thread. Returns immediately. */
    external fun nativeLoadInstrument(id: String, path: String)

    /** setBfree, the tonewheel organ: the names of its programmes. */
    external fun nativeSetBfreePresetNames(): Array<String>
    /** setBfree's own program files, in order (the first of a name wins); read in the background. */
    external fun nativeLoadSetBfreePrograms(files: Array<String>)

    // ------------------------------------------------------------- surge xt
    //
    // Bringing Surge up scans 641 patches, so it happens on a loader thread and
    // `nativeSurgeReady` says when the library can be asked about itself. Until
    // then the node renders silence and the rest of the rig is unaffected.
    external fun nativeInitSurge(dataPath: String, homePath: String)
    external fun nativeSurgeReady(): Boolean

    external fun nativeSurgePatchCount(): Int
    /** "Category/Name" — the stable address a saved patch stores. */
    external fun nativeSurgePatchName(index: Int): String
    /** The file of the patch [nativeSurgeLoadPatchNamed] would load; empty if none. For export. */
    external fun nativeSurgePatchPath(name: String): String
    external fun nativeSurgeCurrentPatchName(): String
    /** Asynchronous: loading a patch opens and parses a file. */
    external fun nativeSurgeLoadPatchNamed(name: String)

    // --------------------------------------------------------------- dexed
    //
    // A DX7 voice is addressed by "Bank/NAME". Bank loading is file IO and runs
    // on the loader thread; selecting a voice is a 128-byte unpack and is cheap.
    external fun nativeLoadDexedBanks(dirs: Array<String>)
    /** Content was added to the engines' folders: FluidSynth, Dexed and Surge look again (in the background). */
    external fun nativeRescanContent()
    /** Surge's folder for the player's own patches; empty before Surge is up. */
    external fun nativeSurgeUserPatchesPath(): String
    external fun nativeDexedVoiceCount(): Int
    external fun nativeDexedVoiceName(index: Int): String
    /** The voice [nativeDexedSelectVoiceNamed] would pick, as its cartridge has it (128 packed bytes); null if none. */
    external fun nativeDexedVoicePacked(name: String): ByteArray?
    external fun nativeDexedCurrentVoiceName(): String
    external fun nativeDexedSelectVoiceNamed(name: String)

    // --- Plaits -------------------------------------------------------------
    // Sixteen synthesis models, already compiled into the binary because Surge
    // vendors them. No library to scan, so there is nothing async here.
    external fun nativePlaitsEngineNames(): Array<String>

    // --- Rings --------------------------------------------------------------
    // The six resonator models, by the names a song stores. Rings exists only
    // as a song's instance, so these come from the class, not from a node.
    external fun nativeRingsModelNames(): Array<String>

    // --- OB-Xf --------------------------------------------------------------
    // The patch library is the class's (there may be no OB-Xf instance yet):
    // every .fxp under [dirs], by "Category/Name", the first folder winning.
    // Scanned in the background; a patch asked for before then is applied after.
    external fun nativeInitObxf(dirs: Array<String>)
    external fun nativeObxfPatchNames(): Array<String>

    // --- amsynth -------------------------------------------------------------
    // As OB-Xf's: every preset of every .bank under [dirs], by "Bank/Preset".
    external fun nativeInitAmsynth(dirs: Array<String>)
    external fun nativeAmsynthPresetNames(): Array<String>

    // --- Aeolus --------------------------------------------------------------
    // Where the stops are and where computed waves are kept. An Aeolus sound
    // is an instrument and its stops, which are parameters.
    external fun nativeInitAeolus(stops: String, waves: String)
    /** The instruments the stops define ("Aeolus", "Aeolus1", "Aeolus2"): an Aeolus sound's preset. */
    external fun nativeAeolusInstrumentNames(): Array<String>

    // ----------------------------------------------------------- fluidsynth
    //
    // SF2 and SF3 SoundFonts. Fonts live beside the instrument library, not in
    // the APK -- they are content with their own licences. Both the font and
    // the preset are addressed by NAME, which is what a saved patch stores.
    external fun nativeInitFluid(dirs: Array<String>)

    external fun nativeFluidFontCount(): Int
    external fun nativeFluidFontName(index: Int): String
    external fun nativeFluidCurrentFont(): String
    /** The file of the font [nativeFluidLoadFontNamed] would load; empty if none. For export. */
    external fun nativeFluidFontPath(name: String): String
    /** Asynchronous: a font is megabytes of samples, decoded for SF3. */
    external fun nativeFluidLoadFontNamed(name: String)

    /** The font's presets by index, in bank and program order. */
    external fun nativeFluidCurrentPreset(): Int

    /**
     * The graph, generically: enough to walk it without knowing what is in it.
     *
     * Saving a patch needs exactly this, and so will the editor — which is why
     * it is a general surface rather than a save-setBfree function. Parameters
     * are addressed by index here and by NAME in the file: an index is what
     * changes when someone inserts an enum value, so a file must not contain one.
     */
    external fun nativeNodeCount(): Int
    external fun nativeNodeType(index: Int): String
    external fun nativeNodeParamCount(index: Int): Int
    external fun nativeNodeParamName(index: Int, param: Int): String
    external fun nativeGetNodeParam(index: Int, param: Int): Float
    // --- instances: a song's sounds, several of one engine if it wants (AudioEngine.h)
    /**
     * A new instance of the engine whose nodes are called [engine] (RackEngine.nodeType:
     * "Surge XT"), added while audio runs; its index, or -1.
     */
    external fun nativeAddInstance(engine: String): Int
    external fun nativeInstanceCount(): Int
    /** How many instances the rack can hold. */
    external fun nativeMaxInstances(): Int
    /** The engines this build has, by their nodes' names; and its kinds of insert effect. */
    external fun nativeEngineNames(): Array<String>
    external fun nativeFxTypeNames(): Array<String>
    /** The graph ordinal of its engine node, for the node calls. */
    external fun nativeInstanceNode(i: Int): Int
    /** The graph ordinal of its insert effect. */
    external fun nativeInstanceFxNode(i: Int): Int
    /** The graph ordinal of its MIDI zone (keyLow, keyHigh, transpose, channelIn...: by name, as any node's). */
    external fun nativeInstanceZoneNode(i: Int): Int
    /** Gives it a preset by name ([path] for an SFZ instrument, [program] for a SoundFont; -1 if none). */
    external fun nativeInstanceLoadPreset(i: Int, name: String, program: Int, path: String?)
    external fun nativeInstanceBusy(i: Int): Boolean
    external fun nativeInstancePreset(i: Int): String
    /** What instance [i] sounds like now, by the name a song asks for it with ("" for setBfree); a FluidSynth's preset in its font, or -1. */
    external fun nativeInstanceSound(i: Int): String
    external fun nativeInstanceProgram(i: Int): Int
    /** A song's insert effect, whole: a fresh effect of the kind called [type] ("delay") that starts at these values. */
    external fun nativeFxConfigure(index: Int, type: String, names: Array<String>, values: FloatArray)
    /** A value as the player reads it ("250 ms", "1/8"), or null. */
    external fun nativeNodeParamDisplay(index: Int, param: Int, value: Float): String?
    /** A parameter's range: [min, max, 1 if whole numbers only] (PLAN.md D6). */
    external fun nativeNodeParamRange(index: Int, param: Int): FloatArray

    external fun nativeSetNodeParam(index: Int, param: Int, value: Float)


    // ------------------------------------------------------------ direct USB
    //
    // The two direct modes, where this process -- not snd-usb-audio -- drives
    // the device. Kotlin owns the connection (permission, claim, release);
    // native owns everything that needs the descriptors, so the parser that
    // plans the claim is the one that opens the endpoints.

    /** Parses getRawDescriptors(); see [UsbPlan] for the layout. */
    external fun nativeUsbPlan(raw: ByteArray, preferUmp: Boolean): IntArray

    /**
     * Rate, then altsetting, then URBs. The interfaces in the plan must already
     * be claimed on [fd]. Null on success, otherwise why not.
     */
    external fun nativeStartUsbAudio(fd: Int, raw: ByteArray, bufferMs: Int, preferredRate: Int): String?

    /** Stops the direct output and returns the streaming interfaces to alt 0. */
    external fun nativeStopUsbAudio(fd: Int, raw: ByteArray)

    /** `port` is the cable (MIDI 1.0) or group (MIDI 2.0). Null on success. */
    external fun nativeStartUsbMidi(fd: Int, raw: ByteArray, preferUmp: Boolean, port: Int): String?

    /** Whether MIDI out on the direct USB path is running. */
    external fun nativeUsbMidiOutReady(): Boolean

    /** MIDI bytes to the device's MIDI OUT endpoint (direct USB). Bytes accepted, or -errno. */
    external fun nativeUsbMidiSend(data: ByteArray): Int

    /** The click (I12.2): beats <= 0 runs until stopped. Returns ns until the first click is heard. */
    /**
     * The click from its next beat: [beats] in all (0: until stopped), the
     * first [soundBeats] heard and the bar's first beat accented within the
     * first [accentBeats] (-1: all of them, 0: none). Returns the ns until
     * its first beat is heard.
     */
    external fun nativeClickStart(bpm: Double, beatsPerBar: Int, beats: Int, soundBeats: Int, accentBeats: Int,
                                  gain: Float, midi: Boolean): Long
    /**
     * The click with a pattern per beat of the bar (ClickPattern: 3 first, 2
     * group start, 1 beat, 0 silent) and a lead bar played once first (empty:
     * none); the rest as [nativeClickStart]. Returns the delay until it is heard (ns).
     */
    external fun nativeClickStartPattern(bpm: Double, bar: ByteArray, lead: ByteArray, beats: Int, soundBeats: Int,
                                         accentBeats: Int, gain: Float, midi: Boolean): Long
    external fun nativeClickStop(midi: Boolean)
    /**
     * The click on an Android output device of its own ([android.media.AudioDeviceInfo.getId]),
     * or back in the main mix (-1) (S12.4). Returns the device it plays on, -1 for the main mix.
     */
    external fun nativeClickOutput(deviceId: Int): Int
    external fun nativeClickRunning(): Boolean
    external fun nativeClickTempo(bpm: Double)
    /** The song's tempo for tempo-synced delays and LFOs (I12.1); 0 = none (they assume 120). */
    external fun nativeSetTempo(bpm: Double)
    /** MIDI clock out at [bpm], 24 ticks a beat, to the direct-USB MIDI out; 0 stops it. */
    external fun nativeMidiClock(bpm: Double)
    external fun nativeMidiClockTicks(): Long

    /**
     * The rack (AudioEngine.h): engine [i]'s MIDI and audio wires, switched and
     * ramped without a recompile. Order: sfizz, setBfree, surge, dexed, plaits, fluid.
     */
    external fun nativeRackWire(i: Int, midiOn: Boolean, audioOn: Boolean, gain: Float)

    /** TEST: stall the USB reap loop once for [ms], to reproduce a starved IN queue. */
    external fun nativeUsbTestStall(ms: Int)

    /** Controllers [low]/[high] (bit n = CC n, CC 64+n) go into the selection ring; [learn]: all of them. */
    external fun nativeWatchControllers(low: Long, high: Long, learn: Boolean)

    /** The MIDI monitor: newest messages in and out, oldest first, then the running total. */
    external fun nativeMidiRecent(): IntArray

    /** Program Changes received over direct USB: (channel << 24 | msb << 16 | lsb << 8 | program). */
    external fun nativeDrainPrograms(): IntArray

    /** One complete SysEx message received over direct USB, or null if none is waiting. */
    external fun nativeUsbSysexDrain(): ByteArray?

    /** Builds the graph if no sink has, so the instrument loaders have nodes. */
    external fun nativePrepareGraph()

    /**
     * The master volume in dB, applied at the very end of the chain -- after the
     * limiter, before the single conversion to the device's format. 0 dB is
     * unity; the range is [MASTER_MIN_DB, MASTER_MAX_DB] and the bottom is
     * silence. Not part of a patch: it belongs to the room, not the sound.
     */
    external fun nativeSetMasterDb(db: Float)

    const val MASTER_MIN_DB = -40f
    const val MASTER_MAX_DB = 12f

    /** GET_INTERFACE: what the DEVICE says is active; -1 if it will not answer. */
    external fun nativeUsbAltSetting(fd: Int, iface: Int): Int

    /** USBDEVFS_CONNECT: give a released interface back to its kernel driver. */
    external fun nativeUsbReconnectKernel(fd: Int, iface: Int): Boolean

    /** USBDEVFS_RESET: the fallback when reconnecting does not bring ALSA back. */
    external fun nativeUsbReset(fd: Int): Boolean

    /**
     * Asks the device itself how it is: [halted, clockValid, rate, alt].
     * -1 means the control transfer failed. See the native side for why this
     * exists at all -- nothing in the data path can see THE LATCH.
     */
    external fun nativeUsbHealthProbe(fd: Int, raw: ByteArray): IntArray

    /** snd-usb-audio's card short name, by the rule tested in engine/. */
    external fun nativeAlsaCardName(product: String?, vid: Int, pid: Int): String

    /** snd-usb-audio's MIDI port name: "card jack", or "card MIDI n" without one. */
    external fun nativeAlsaMidiPortName(card: String, jack: String?, index: Int): String

    /** Decoded [nativeUsbPlan]. Indices must match native_bridge.cpp. */
    class UsbPlan(v: IntArray) {
        val audioOk = v.isNotEmpty() && (v[0] and 1) != 0
        val midiOk = v.isNotEmpty() && (v[0] and 2) != 0
        val midiUmp = v.isNotEmpty() && (v[0] and 4) != 0
        val configValue = v.getOrElse(1) { -1 }
        val audioInterface = v.getOrElse(2) { -1 }
        val audioAlt = v.getOrElse(3) { -1 }
        /** 0 none, 1 implicit (the CP-88), 2 explicit. */
        val feedback = v.getOrElse(4) { 0 }
        val channels = v.getOrElse(7) { 0 }
        val subslotBytes = v.getOrElse(8) { 0 }
        val bitResolution = v.getOrElse(9) { 0 }
        val midiInterface = v.getOrElse(10) { -1 }
        val midiPortCount = v.getOrElse(12) { 0 }.coerceAtLeast(0)

        /**
         * The AudioControl interface, or -1.
         *
         * On UAC2 it carries the clock, so audio has to claim it too — see
         * planAudioOut. It is named separately because it is the one claimed
         * interface that is NOT streaming: waiting for the kernel to stop
         * streaming it would wait for something that never happens.
         */
        val controlInterface = v.getOrElse(13) { -1 }

        val portStringIndex: IntArray
        /** What "USB interface" audio claims: the audio function's interfaces. */
        val audioInterfaces: List<Int>
        /** What "USB interface" MIDI claims: the MIDI streaming interface. */
        val midiInterfaces: List<Int>
        /** What "USB device" claims: every interface of the configuration. */
        val allInterfaces: List<Int>

        /** The audio interfaces that actually carry samples. */
        val streamingInterfaces: List<Int> get() = audioInterfaces.filter { it != controlInterface }

        init {
            var i = 14
            portStringIndex = IntArray(midiPortCount) { v.getOrElse(i + it) { 0 } }
            i += midiPortCount
            fun list(): List<Int> {
                val n = v.getOrElse(i) { 0 }.coerceAtLeast(0)
                val out = (0 until n).map { v.getOrElse(i + 1 + it) { -1 } }
                i += 1 + n
                return out
            }
            audioInterfaces = list()
            midiInterfaces = list()
            allInterfaces = list()
        }
    }

    /**
     * The engine's figures, each found by its NAME in [nativeStatNames]: the
     * order they come in is the engine's own business (REVIEW S6). A figure
     * this class asks for that the engine does not have stops the app the
     * first time the figures are read, which is as it starts.
     */
    class Stats(private val v: FloatArray) {
        private object At {
            private val names = nativeStatNames().withIndex().associate { (i, n) -> n to i }
            private fun at(name: String) = names[name] ?: error("the engine has no figure called '$name'")
            val latencyMs = at("latencyMs")
            val cpuLoadPercent = at("cpuLoadPercent")
            val callbackMaxMs = at("callbackMaxMs")
            val xRuns = at("xRuns")
            val burstFrames = at("burstFrames")
            val bufferFrames = at("bufferFrames")
            val sampleRate = at("sampleRate")
            val activeVoices = at("activeVoices")
            val sharingMode = at("sharingMode")
            val performanceMode = at("performanceMode")
            val usesAAudio = at("usesAAudio")
            val midiMessages = at("midiMessages")
            val running = at("running")
            val probeState = at("probeState")
            val roundTripMs = at("roundTripMs")
            val inputPeak = at("inputPeak")
            val inputLatencyMs = at("inputLatencyMs")
            val loading = at("loading")
            val ringUnderruns = at("ringUnderruns")
            val ringFillMs = at("ringFillMs")
            val renderMaxMs = at("renderMaxMs")
            val ringTargetMs = at("ringTargetMs")
            val outputPeak = at("outputPeak")
            val deviceId = at("deviceId")
            val stalledSeconds = at("stalledSeconds")
            val timestampOk = at("timestampOk")
            val streamState = at("streamState")
            val usbActive = at("usbActive")
            val usbRunning = at("usbRunning")
            val usbDeficitMs = at("usbDeficitMs")
            val usbHolds = at("usbHolds")
            val usbAltErrors = at("usbAltErrors")
            val usbErrors = at("usbErrors")
            val usbFeedbackRate = at("usbFeedbackRate")
            val usbMaxGapMs = at("usbMaxGapMs")
            val usbMaxAltMs = at("usbMaxAltMs")
            val usbLastAltMs = at("usbLastAltMs")
            /** By reason: proof, gap, lost, bad ask, slow burst, starve. */
            val usbHoldsBy = listOf("Proof", "Gap", "Lost", "BadAsk", "SlowBurst", "Starve").map { at("usbHolds$it") }
        }

        val latencyMs get() = v[At.latencyMs]
        val cpuLoadPercent get() = v[At.cpuLoadPercent]
        val callbackMaxMs get() = v[At.callbackMaxMs]
        val xRuns get() = v[At.xRuns].toInt()
        val burstFrames get() = v[At.burstFrames].toInt()
        val bufferFrames get() = v[At.bufferFrames].toInt()
        val sampleRate get() = v[At.sampleRate].toInt()
        val activeVoices get() = v[At.activeVoices].toInt()
        val sharingMode get() = v[At.sharingMode].toInt()
        val performanceMode get() = v[At.performanceMode].toInt()
        val usesAAudio get() = v[At.usesAAudio].toInt() == 1
        val midiMessages get() = v[At.midiMessages].toLong()
        val running get() = v[At.running].toInt() == 1
        val ringUnderruns get() = v[At.ringUnderruns].toInt()
        val ringFillMs get() = v[At.ringFillMs]
        val renderMaxMs get() = v[At.renderMaxMs]
        val ringTargetMs get() = v[At.ringTargetMs]

        /** Peak of what is actually leaving the box, 0..1, decayed over ~60 ms. */
        val outputPeak get() = v[At.outputPeak]

        /**
         * The device the stream is REALLY on.
         *
         * Not the one that was asked for: AAudio silently falls back to the
         * built-in speaker when a requested device has gone away, so this is the
         * only way to notice that a recovery landed somewhere useless.
         */
        val deviceId get() = v[At.deviceId].toInt()

        /**
         * How long the HARDWARE has presented nothing, in seconds. 0 when
         * healthy.
         *
         * This is the number that separates "the app stopped making audio" from
         * "the audio stopped leaving the box", because it comes from the HAL's
         * own timestamp rather than from anything this process does. Read it
         * together with [outputPeak]: signal present AND this counting up is
         * the dropout that needs a replug, and nothing else looks like that.
         *
         * Seconds rather than a frame position on purpose -- an int64 of frames
         * stops being exact as a float after about six minutes at 44100 Hz,
         * which is exactly the timescale the fault lives on.
         */
        val stalledSeconds get() = v[At.stalledSeconds]

        /** 0 when the HAL gave no timestamp, so absent cannot pass for healthy. */
        val timestampOk get() = v[At.timestampOk].toInt() == 1

        /** oboe::StreamState. 2 = Open, 4 = Started, 6 = Paused, 8 = Stopped. */
        val streamState get() = v[At.streamState].toInt()

        // --- direct USB -------------------------------------------------------
        val usbActive get() = v[At.usbActive].toInt() == 1
        val usbRunning get() = v[At.usbRunning].toInt() == 1
        /** Wall time minus the audio the controller says it put on the wire. */
        val usbDeficitMs get() = v[At.usbDeficitMs]
        /** Holds: each a short silence by design, never a latch. */
        val usbHolds get() = v[At.usbHolds].toInt()
        /** Holds whose alt cycle was refused, so the FIFO was not emptied. Must stay 0. */
        val usbAltErrors get() = v[At.usbAltErrors].toInt()
        val usbErrors get() = v[At.usbErrors].toInt()
        val usbFeedbackRate get() = v[At.usbFeedbackRate]
        val usbMaxGapMs get() = v[At.usbMaxGapMs]
        /** Holds by reason: proof, gap, lost, bad ask, slow burst, starve. */
        val usbHoldsBy: List<Int> get() = At.usbHoldsBy.map { v[it].toInt() }
        /** The alt cycle a hold ends with, which empties the device's FIFO: most of a hold's silence. */
        val usbMaxAltMs get() = v[At.usbMaxAltMs]
        val usbLastAltMs get() = v[At.usbLastAltMs]

        /** The unambiguous combination: making signal, and nothing coming out. */
        val audioStalled get() = timestampOk && stalledSeconds > 1.0f && outputPeak > 0.001f
        val probeState get() = v[At.probeState].toInt()
        val roundTripMs get() = v[At.roundTripMs]
        val inputPeak get() = v[At.inputPeak]
        val inputLatencyMs get() = v[At.inputLatencyMs]
        val loading get() = v[At.loading].toInt() == 1
        /** Kept in step with SfizzNode::prepare(). */
        val voiceLimit get() = 64

        val probeText get() = when (probeState) {
            0 -> "unavailable (no input stream)"
            1 -> "ready"
            2 -> "arming…"
            3 -> "listening…"
            4 -> "ROUND TRIP ${"%.2f".format(roundTripMs)} ms"
            5 -> "FAILED — nothing came back"
            else -> "?"
        }

        // Oboe's SharingMode: 0 = Exclusive, 1 = Shared.
        val sharingModeText get() = when (sharingMode) {
            0 -> "EXCLUSIVE"
            1 -> "SHARED"
            else -> "?"
        }

        // Oboe's PerformanceMode: 10 = None, 11 = PowerSaving, 12 = LowLatency.
        val performanceModeText get() = when (performanceMode) {
            10 -> "NONE"
            11 -> "POWER_SAVING"
            12 -> "LOW_LATENCY"
            else -> "?"
        }
    }

    fun stats() = Stats(nativeGetStats())
}
