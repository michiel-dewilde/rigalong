package com.rigalong

import android.content.Context
import android.content.SharedPreferences

/**
 * What the engines play from, on this device: the SFZ instruments sfizz
 * loads, and the folders Dexed, FluidSynth and Surge XT read their banks,
 * SoundFonts and patches from -- brought up at start, added to by Import, and
 * read back for a patch saved as its engine's own file.
 */
class EngineContent(private val context: Context, private val prefs: SharedPreferences) {

    private val filesDir get() = context.filesDir
    private val assets get() = context.assets
    private fun getExternalFilesDir(type: String?) = context.getExternalFilesDir(type)

    /** Every engine's content, once per process: the first instrument, then Surge XT, Dexed, FluidSynth, OB-Xf, amsynth and Aeolus. */
    fun start() {
        loadFirstInstrument()
        startSurge()
        startDexed()
        startSetBfreePrograms()
        startFluid()
        startObxf()
        startAmsynth()
        startAeolus()
    }

    /**
     * OB-Xf's patch library. The 493 patches OB-Xf ships come in the APK as one
     * zip (app/build.gradle.kts, packObxfPatches) and are unpacked into the app's
     * own storage the first time, and again when the APK carries a different set
     * -- the zip's length, kept in [OBXF_MARK], says which one is there. The
     * external `obxf/` folder is the player's, for .fxp files of their own, and
     * is searched first, so a patch of theirs wins over a factory one of the
     * same name.
     *
     * There may be no OB-Xf instance at all: the library is the class's, and a
     * song that asks for a patch before it is listed gets it once it is.
     */
    private fun startObxf() {
        val factory = java.io.File(filesDir, "obxf")
        val external = java.io.File(getExternalFilesDir(null), "obxf").apply { mkdirs() }
        Thread({
            runCatching { installObxfPatches(factory) }
                .onFailure { android.util.Log.e("rigalong-ui", "OB-Xf's patches were not unpacked: $it") }
            NativeBridge.nativeInitObxf(arrayOf(external.absolutePath, factory.absolutePath))
        }, "obxf-patches").start()
    }

    /**
     * amsynth's banks, as OB-Xf's patches: the 28 it ships from the APK's zip
     * into the app's own storage, and the external `amsynth/` folder for .bank
     * files of the player's own, searched first.
     */
    private fun startAmsynth() {
        val factory = java.io.File(filesDir, "amsynth")
        val external = java.io.File(getExternalFilesDir(null), "amsynth").apply { mkdirs() }
        Thread({
            runCatching { unpackZipAsset(AMSYNTH_ZIP, factory) }
                .onFailure { android.util.Log.e("rigalong-ui", "amsynth's banks were not unpacked: $it") }
            NativeBridge.nativeInitAmsynth(arrayOf(external.absolutePath, factory.absolutePath))
        }, "amsynth-banks").start()
    }

    /**
     * Aeolus's stops from the APK into the app's own storage, as OB-Xf's patches,
     * and a folder for the waves the organ computes from them -- Aeolus's own
     * .ae1 files, 51 MB for the default organ, which make the next start read
     * instead of compute (2 s against 9 on the laptop). Those files record the
     * rate and the tuning they were made for, not the stops, so a new set of
     * stops empties the folder.
     */
    private fun startAeolus() {
        val stops = java.io.File(filesDir, "aeolus-stops")
        val waves = java.io.File(filesDir, "aeolus-waves").apply { mkdirs() }
        Thread({
            runCatching { if (unpackZipAsset(AEOLUS_ZIP, stops)) waves.listFiles()?.forEach { it.delete() } }
                .onFailure { android.util.Log.e("rigalong-ui", "Aeolus's stops were not unpacked: $it") }
            NativeBridge.nativeInitAeolus(stops.absolutePath, waves.absolutePath)
        }, "aeolus-stops").start()
    }

    private fun installObxfPatches(dir: java.io.File) { unpackZipAsset(OBXF_ZIP, dir) }

    /**
     * Unpacks the APK's [zip] into [dir] -- the app's own folder for that
     * engine -- unless the set there is already that one: the zip's length,
     * kept in [OBXF_MARK] inside the folder, says which it is. Replaced whole,
     * so what a newer set dropped goes with it. True if it unpacked.
     */
    private fun unpackZipAsset(zip: String, dir: java.io.File): Boolean {
        val version = runCatching { assets.openFd(zip).use { it.length.toString() } }.getOrNull()
            ?: runCatching { assets.open(zip).use { it.available().toString() } }.getOrNull()
            ?: return false
        val mark = java.io.File(dir, OBXF_MARK)
        if (mark.exists() && mark.readText().trim() == version) return false
        // Ours alone, so replaced whole: a patch the new set dropped goes with it.
        dir.deleteRecursively()
        dir.mkdirs()
        val base = dir.canonicalFile
        var count = 0
        java.util.zip.ZipInputStream(assets.open(zip).buffered()).use { zip ->
            while (true) {
                val e = zip.nextEntry ?: break
                val out = java.io.File(base, e.name).canonicalFile
                if (!out.path.startsWith(base.path + java.io.File.separator)) continue
                if (e.isDirectory) { out.mkdirs(); continue }
                out.parentFile?.mkdirs()
                out.outputStream().use { zip.copyTo(it) }
                count++
            }
        }
        mark.writeText(version)
        android.util.Log.i("rigalong-ui", "$zip unpacked: $count files")
        return true
    }

    /**
     * Brings the DX7 up. The 33 cartridges that ship in the APK are seeded into
     * internal storage once; anything the user drops into the external `dx7/`
     * folder is read as well, so a personal collection sits alongside rather
     * than replacing the built-in one.
     */
    /**
     * setBfree's own programs -- default.pgm (111) and popular.pgm -- copied from
     * the APK each start (a few kB; a newer APK's win) and read by setBfree's
     * own parser. They come after our nine registrations in its presets.
     */
    private fun startSetBfreePrograms() {
        val dir = java.io.File(filesDir, "setbfree").apply { mkdirs() }
        val files = runCatching {
            assets.list("setbfree")?.sorted()?.map { name ->
                java.io.File(dir, name).also { out -> assets.open("setbfree/$name").use { i -> out.outputStream().use { i.copyTo(it) } } }
            }
        }.onFailure { android.util.Log.e("rigalong-ui", "setBfree's programs were not copied: $it") }.getOrNull().orEmpty()
        // default.pgm before popular.pgm: the first of a name wins.
        NativeBridge.nativeLoadSetBfreePrograms(files.sortedBy { if (it.name == "default.pgm") 0 else 1 }
            .map { it.absolutePath }.toTypedArray())
    }

    private fun startDexed() {
        val builtin = java.io.File(filesDir, "dx7").apply { mkdirs() }
        if (builtin.listFiles { f -> f.name.endsWith(".syx") }.isNullOrEmpty()) {
            runCatching {
                assets.list("dx7")?.forEach { name ->
                    assets.open("dx7/$name").use { input ->
                        java.io.File(builtin, name).outputStream().use { input.copyTo(it) }
                    }
                }
            }.onFailure { android.util.Log.e("rigalong-ui", "could not seed dx7 banks: $it") }
        }
        val external = java.io.File(getExternalFilesDir(null), "dx7").apply { mkdirs() }
        NativeBridge.nativeLoadDexedBanks(
            arrayOf(builtin.absolutePath, external.absolutePath)
        )
    }

    /**
     * Brings FluidSynth up and lists the SoundFonts it can see.
     *
     * SoundFonts are CONTENT, like the SFZ instruments: they have their own
     * licences, and a General MIDI font is 30 MB or more -- those stay out of
     * the APK, and `tools/install_soundfont.sh` puts one in the external folder.
     * The one FluidSynth itself ships IS seeded, as every engine's factory set is
     * (Michiel, 2026-12-01: "I always want all factory patches available if
     * license allowed and small"): VintageDreamsWaves-v2.sf2, 315 kB, freeware
     * to redistribute unaltered with its copyright notice, which travels with it
     * (app/build.gradle.kts, copyFluidFactory).
     */
    private fun startFluid() {
        val builtin = java.io.File(filesDir, "soundfonts").apply { mkdirs() }
        runCatching {
            assets.list("soundfonts")?.forEach { name ->
                val out = java.io.File(builtin, name)
                if (!out.exists()) assets.open("soundfonts/$name").use { input -> out.outputStream().use { input.copyTo(it) } }
            }
        }.onFailure { android.util.Log.e("rigalong-ui", "could not seed FluidSynth's font: $it") }
        val external = java.io.File(getExternalFilesDir(null), "soundfonts").apply { mkdirs() }
        NativeBridge.nativeInitFluid(
            arrayOf(builtin.absolutePath, external.absolutePath)
        )
    }

    /**
     * Brings Surge up. Asynchronous on purpose: constructing it scans 641
     * patches and 188 wavetables, 41 ms of file work that has no business on the
     * way through start-up. Until it finishes, the node renders silence and
     * everything else plays normally.
     *
     * The content lives beside the instrument library, in a real directory:
     * Surge takes a filesystem path, so it cannot read out of an APK. Its own
     * factory set (641 patches, the wavetables) comes in the APK as one zip
     * and is unpacked there the first time ([installSurgeFactory]); the full
     * 483 MB library can still be put in its place with
     * tools/install_surge_data.sh.
     */
    private fun startSurge() {
        val data = java.io.File(getExternalFilesDir(null), "surge-xt")
        // Writable and app-private: sst-plugininfra's homePath() THROWS if HOME
        // is unset, and Android makes no promise about it.
        val home = java.io.File(filesDir, "surge-home").apply { mkdirs() }
        if (!surgeFactoryDue(data)) {
            NativeBridge.nativeInitSurge(data.absolutePath, home.absolutePath)
            return
        }
        // The first start (or a newer set after an update): unpacked first, off
        // the main thread -- some seconds -- and Surge brought up on what it finds.
        Thread({
            runCatching { installSurgeFactory(data) }
                .onFailure { android.util.Log.e("rigalong-ui", "Surge XT's factory set was not unpacked: $it") }
            NativeBridge.nativeInitSurge(data.absolutePath, home.absolutePath)
        }, "surge-factory").start()
    }

    /** The APK's zip of Surge XT's factory set, by its length: what [SURGE_MARK] records as installed. */
    private fun surgeFactoryVersion(): String? =
        runCatching { assets.openFd(SURGE_ZIP).use { it.length.toString() } }.getOrNull()
            ?: runCatching { assets.open(SURGE_ZIP).use { it.available().toString() } }.getOrNull()

    /**
     * Whether the factory set is to be unpacked: the APK has one, and the
     * folder has none -- or has the one an earlier version of the app put
     * there. A set somebody installed by hand (no mark) is never touched.
     */
    private fun surgeFactoryDue(data: java.io.File): Boolean {
        val version = surgeFactoryVersion() ?: return false
        val mark = java.io.File(data, SURGE_MARK)
        return if (mark.exists()) mark.readText().trim() != version
        else !java.io.File(data, "patches_factory").isDirectory
    }

    private fun installSurgeFactory(data: java.io.File) {
        val version = surgeFactoryVersion() ?: return
        val t0 = android.os.SystemClock.elapsedRealtime()
        data.mkdirs()
        val base = data.canonicalFile
        var count = 0
        java.util.zip.ZipInputStream(assets.open(SURGE_ZIP).buffered()).use { zip ->
            while (true) {
                val e = zip.nextEntry ?: break
                val out = java.io.File(base, e.name).canonicalFile
                // Only ever inside the folder, whatever a name says.
                if (!out.path.startsWith(base.path + java.io.File.separator)) continue
                if (e.isDirectory) { out.mkdirs(); continue }
                out.parentFile?.mkdirs()
                out.outputStream().use { zip.copyTo(it) }
                count++
            }
        }
        java.io.File(data, SURGE_MARK).writeText(version)
        android.util.Log.i("rigalong-ui", "Surge XT's factory set unpacked: $count files in " +
            "${android.os.SystemClock.elapsedRealtime() - t0} ms")
    }

    // -------------------------------------------------- sfizz's instruments

    /**
     * The SFZ instruments installed: the app's own (seeded from its assets) and
     * the folder a player fills, by Import or with adb:
     *   /sdcard/Android/data/com.rigalong/files/instruments/
     */
    var library: List<Instrument> = emptyList()
        private set

    /** What the first sfizz was last given here: what "as loaded" means for a new song. */
    var currentInstrument: Instrument? = null
        private set

    /**
     * Rescans the library and loads the remembered instrument by **id**. The id
     * is what a patch stores; the path is resolved here and never persisted.
     */
    private fun loadFirstInstrument() {
        // Two places are searched, in order:
        //   1. the app's private files dir, seeded from assets on first run, so
        //      the app always makes a sound out of the box;
        //   2. the external instruments dir, for libraries pushed by the user.
        //
        // Note the external dir is NOT reliable for adb push: a folder created by
        // `adb shell mkdir` is owned by the shell user and the app cannot read it.
        // Create it from here first, then push into it.
        val privateDir = java.io.File(filesDir, "instruments").apply { mkdirs() }
        val externalDir = java.io.File(getExternalFilesDir(null), "instruments").apply { mkdirs() }

        copyAssetInstruments(privateDir)

        // External first: a real library beats the seeded fallback of the same id.
        library = InstrumentLibrary.scan(listOf(externalDir, privateDir))

        val wanted = prefs.getString("instrumentId", null)
        val chosen = library.firstOrNull { it.id == wanted } ?: library.firstOrNull()
        if (chosen != null) select(chosen)
    }

    /** [instrument] into the first sfizz, remembered for the next start; the heads of its samples warmed. */
    fun select(instrument: Instrument) {
        currentInstrument = instrument
        prefs.edit().putString("instrumentId", instrument.id).apply()
        NativeBridge.nativeLoadInstrument(instrument.id, instrument.sfz.absolutePath)
        warm(instrument)
    }

    /** The heads of installed instrument [id]'s samples into the page cache: for an added sfizz instance. */
    fun warm(id: String) { library.firstOrNull { it.id == id }?.let { warm(it) } }

    fun select(id: String) { library.firstOrNull { it.id == id }?.let { select(it) } }

    /** The SFZ file of installed instrument [id], or null. */
    fun path(id: String): String? = library.firstOrNull { it.id == id }?.sfz?.absolutePath

    /** When each folder was last read, so it is not read again within [REWARM_MS]. */
    private val warmedAt = java.util.concurrent.ConcurrentHashMap<String, Long>()
    /** One warm-up at a time, the next queued behind it (it used to be skipped). */
    private val warmer = java.util.concurrent.Executors.newSingleThreadExecutor { r ->
        Thread(r, "sfizz-warm").apply { priority = Thread.MIN_PRIORITY; isDaemon = true }
    }

    /** Sample heads are being read into the page cache, and how much so far. */
    @Volatile var warming = false
        private set
    @Volatile var warmedMb = 0
        private set

    /**
     * Reads every sample file of the library so the OS page cache holds them.
     *
     * Measured cause of the remaining dropouts: a single note-on on a COLD sample
     * cost 2.5 ms on the audio thread — a blocking disk read, not computation.
     * Note-on budgeting cannot help with that, because one expensive call is
     * already too late by the time it is noticed. The only real fix is that the
     * data is already in RAM when the key goes down.
     *
     * Ordinary priority, and deliberately NOT pinned to the fast cores: it must
     * never compete with the audio thread. Finishing in 4 s instead of 2 s costs
     * nothing; stealing a big core costs a glitch.
     *
     * Every sfizz instrument, the first sfizz's and an added instance's alike
     * (REVIEW W11: added instances were never warmed, and an instrument chosen
     * while another was warming was skipped).
     */
    private fun warm(instrument: Instrument) {
        // Only the HEAD of each sample is read, not the whole library.
        //
        // What blocks the render thread is the note-START path: sfizz reaching for
        // a sample's preloaded head that is not resident yet. Measured cost of one
        // such read: up to 12 ms, which overruns even a 12 ms ring reserve.
        // Sustained streaming further into a sample is handled by the ring and
        // does not need warming.
        //
        // sfizz preloads 65536 frames per sample, which is 256 kB at 16-bit
        // stereo, so 512 kB per file covers it with margin. For Salamander that is
        // ~330 MB read in about a second, instead of 1.2 GB over a minute.
        // The folder above the instrument's: an instrument may play another's
        // samples (the tightened Salamander plays the big one's).
        val root = instrument.sfz.parentFile?.parentFile ?: instrument.sfz.parentFile ?: return
        val now = System.currentTimeMillis()
        val last = warmedAt[root.path]
        if (last != null && now - last < REWARM_MS) {
            android.util.Log.i("rigalong-ui", "page cache: ${instrument.id} -- ${root.name}/ read ${(now - last) / 1000} s ago")
            return
        }
        warmedAt[root.path] = now
        warmer.execute {
            warming = true
            warmedMb = 0
            val t0 = android.os.SystemClock.uptimeMillis()
            val buf = ByteArray(1 shl 18)
            val headBytesPerFile = 512L * 1024L
            var total = 0L
            try {
                root.walkTopDown()
                    .filter { it.isFile && it.extension.lowercase() in setOf("wav", "flac", "ogg") }
                    .forEach { f ->
                        f.inputStream().use { input ->
                            var fromThisFile = 0L
                            while (fromThisFile < headBytesPerFile) {
                                val n = input.read(buf)
                                if (n <= 0) break
                                fromThisFile += n
                                total += n
                                warmedMb = (total / (1L shl 20)).toInt()
                            }
                        }
                    }
            } catch (e: Exception) {
                // Best effort: a failure here costs performance, never correctness.
                android.util.Log.w("rigalong-ui", "page cache: ${root.name}/ not all read: $e")
            }
            android.util.Log.i("rigalong-ui", "page cache: ${instrument.id} -- ${total shr 20} MB of ${root.name}/ in " +
                "${android.os.SystemClock.uptimeMillis() - t0} ms")
            warming = false
        }
    }

    /** Seeds the private instruments folder from assets, once. */
    private fun copyAssetInstruments(target: java.io.File) {
        val names = runCatching { assets.list("instruments") }.getOrNull() ?: return
        for (name in names) {
            val dest = java.io.File(target, name)
            if (dest.exists()) continue
            runCatching {
                assets.open("instruments/$name").use { input ->
                    dest.outputStream().use { output -> input.copyTo(output) }
                }
            }
        }
    }

    // ------------------------------------------------- Import and file export

    /** An engine's own file put where its engine looks ([com.rigalong.play.EngineHost.installEngineFile]). */
    fun installEngineFile(kind: com.rigalong.model.EngineFiles.Kind, fileName: String, bytes: ByteArray): String? {
        val dir = when (kind) {
            com.rigalong.model.EngineFiles.Kind.SOUNDFONT -> java.io.File(getExternalFilesDir(null), "soundfonts")
            com.rigalong.model.EngineFiles.Kind.DX7_BANK -> java.io.File(getExternalFilesDir(null), "dx7")
            com.rigalong.model.EngineFiles.Kind.SURGE_PATCH -> java.io.File(
                NativeBridge.nativeSurgeUserPatchesPath().ifEmpty { error("Surge XT is still starting; try again in a moment") },
                "Imported")
            com.rigalong.model.EngineFiles.Kind.DX7_VOICE -> error("a single DX7 voice")
        }.apply { mkdirs() }
        val target = com.rigalong.model.EngineFiles.place(dir,
            com.rigalong.model.EngineFiles.installName(fileName, kind), bytes) ?: return null
        // Whole or not at all: an engine scanning the folder never sees half a file.
        val part = java.io.File(dir, ".${target.name}.part")
        part.writeBytes(bytes)
        require(part.renameTo(target)) { "could not put ${target.name} in place" }
        NativeBridge.nativeRescanContent()
        return target.nameWithoutExtension
    }

    /** A patch as its engine's own file ([com.rigalong.play.EngineHost.exportPatch]). */
    fun exportPatch(patch: com.rigalong.model.Patch, name: String): Pair<String, ByteArray>? {
        val export = com.rigalong.model.PatchExport
        val kind = export.kind(patch.engine) ?: return null
        // A patch "as loaded" names no sound of its own: what plays now is it.
        val p = if (!patch.preset.isNullOrEmpty()) patch else when (kind) {
            com.rigalong.model.EngineFiles.Kind.DX7_BANK -> patch.copy(preset = NativeBridge.nativeDexedCurrentVoiceName())
            com.rigalong.model.EngineFiles.Kind.SURGE_PATCH -> patch.copy(preset = NativeBridge.nativeSurgeCurrentPatchName())
            else -> patch.copy(preset = NativeBridge.nativeFluidCurrentFont(),
                program = patch.program ?: NativeBridge.nativeFluidCurrentPreset().coerceAtLeast(0))
        }
        val preset = p.preset?.takeIf { it.isNotEmpty() } ?: error("${kind.engine} has no sound loaded")
        return when (kind) {
            com.rigalong.model.EngineFiles.Kind.DX7_BANK -> {
                val voice = NativeBridge.nativeDexedVoicePacked(preset) ?: error("Dexed has no voice “$preset”")
                export.fileName(name, kind) to export.dexed(p, name, voice)
            }
            com.rigalong.model.EngineFiles.Kind.SURGE_PATCH -> {
                val path = NativeBridge.nativeSurgePatchPath(preset).ifEmpty { error("Surge XT has no patch “$preset”") }
                export.fileName(name, kind) to export.surge(p, name, java.io.File(path).readBytes())
            }
            com.rigalong.model.EngineFiles.Kind.SOUNDFONT -> {
                val font = java.io.File(NativeBridge.nativeFluidFontPath(preset).ifEmpty { error("FluidSynth has no font “$preset”") })
                export.fileName(name, kind, sf3 = font.extension.equals("sf3", ignoreCase = true)) to export.fluid(p, name, font)
            }
            com.rigalong.model.EngineFiles.Kind.DX7_VOICE -> null
        }
    }

    /** An SFZ pack from a zip into the instruments folder ([com.rigalong.play.EngineHost.importInstrumentZip]). */
    fun importInstrumentZip(input: java.io.InputStream, fileName: String): String {
        val id = fileName.substringBeforeLast('.').lowercase()
            .replace(Regex("[^a-z0-9._-]+"), "-").trim('-').ifEmpty { "instrument" }
        val root = java.io.File(getExternalFilesDir(null), "instruments").apply { mkdirs() }
        val target = java.io.File(root, id)
        require(!target.exists()) { "an instrument called '$id' is already installed" }
        val staging = java.io.File(root, ".$id.part").apply { deleteRecursively(); mkdirs() }
        try {
            java.util.zip.ZipInputStream(input.buffered()).use { zip ->
                while (true) {
                    val e = zip.nextEntry ?: break
                    val out = java.io.File(staging, e.name)
                    // No entry may land outside the staging folder (zip slip).
                    require(out.canonicalPath.startsWith(staging.canonicalPath + java.io.File.separator)) {
                        "the zip has a path outside its folder: ${e.name}"
                    }
                    if (e.isDirectory) out.mkdirs()
                    else { out.parentFile?.mkdirs(); out.outputStream().use { zip.copyTo(it) } }
                }
            }
            // A zip of one folder: that folder is the pack.
            val top = staging.listFiles()?.filter { !it.name.startsWith(".") }.orEmpty()
            val pack = if (top.size == 1 && top[0].isDirectory) top[0] else staging
            require(pack.walk().any { it.isFile && it.extension.equals("sfz", true) }) { "no .sfz file in the zip" }
            require(pack.renameTo(target)) { "could not move the pack into place" }
        } finally {
            staging.deleteRecursively()
        }
        val privateDir = java.io.File(filesDir, "instruments")
        library = InstrumentLibrary.scan(listOf(root, privateDir))
        return id
    }
}

/** Surge XT's factory set as the APK carries it (app/build.gradle.kts, packSurgeFactory). */
/** A sample folder read into the page cache is not read again sooner than this. */
private const val REWARM_MS = 10 * 60 * 1000L
private const val SURGE_ZIP = "surge-xt-core.zip"
/** In Surge XT's folder: which zip (by its length) the app unpacked there. Absent: the folder is somebody's own. */
private const val SURGE_MARK = ".rigalong-factory"
/** OB-Xf's patches as the APK carries them (app/build.gradle.kts, packObxfPatches). */
private const val OBXF_ZIP = "obxf-patches.zip"
/** In the app's OB-Xf (or amsynth) folder: which zip (by its length) was unpacked there. */
private const val OBXF_MARK = ".rigalong-set"
/** amsynth's banks as the APK carries them (app/build.gradle.kts, packAmsynthBanks). */
private const val AMSYNTH_ZIP = "amsynth-banks.zip"
/** Aeolus's stops as the APK carries them (app/build.gradle.kts, packAeolusStops). */
private const val AEOLUS_ZIP = "aeolus-stops.zip"
