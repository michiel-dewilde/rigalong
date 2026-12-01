import java.util.zip.ZipEntry
import java.util.zip.ZipOutputStream

import javax.inject.Inject

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    // The new UI (PLAN.md D5): Compose, adaptive for tablet and phone.
    id("org.jetbrains.kotlin.plugin.compose")
}

android {
    namespace = "com.rigalong"
    compileSdk = 36          // Android 16. Costs nothing in device support.

    defaultConfig {
        applicationId = "com.rigalong"
        // minSdk is the only setting that limits who can install this. 29 is
        // forced by AMidi (native MIDI), which is non-negotiable here.
        // Android 10+ is ~98% of active devices.
        minSdk = 29
        // Since 2026-08-31, Google Play requires new apps and updates to target
        // API 36. Not an improvement -- the entry requirement.
        targetSdk = 36
        versionCode = 1
        versionName = "0.0.1"

        // The tablet is arm64. Building only this ABI keeps builds fast.
        ndk { abiFilters += "arm64-v8a" }

        externalNativeBuild {
            cmake {
                // Oboe's prefab package is built against the shared STL, while the
                // NDK defaults to c++_static. Without this the configure fails with
                // CXX1212 "static STL but library requires a shared STL".
                // AGP packages libc++_shared.so into the APK automatically.
                arguments += "-DANDROID_STL=c++_shared"

                // ADDRESS SANITIZER on demand: ./gradlew assembleDebug -Pasan
                // Needs the runtime in jniLibs and wrap.sh in resources, and a
                // DEBUGGABLE build so wrap.sh is honoured. Diagnostic only --
                // never judge audio from it.
                if (project.hasProperty("asan")) {
                    arguments += "-DRIGALONG_ASAN=ON"
                }

                // Build OUR library, and only our library.
                //
                // Without this, AGP asks ninja for every target it discovered,
                // which includes each dependency's own executables -- FluidSynth
                // alone adds two dozen unit test programs that upstream marked
                // EXCLUDE_FROM_ALL precisely so they would not be built. They do
                // not link here (they bypass libfluidsynth and so never see our
                // Ogg decoder) and they are not wanted anyway.
                targets += "rigalong"
            }
        }
    }

    // Pinned to what is actually installed. Without this, AGP looks for its own
    // default NDK version and fails because only this one is present.
    ndkVersion = "30.0.16248370"

    buildFeatures {
        prefab = true        // required to consume Oboe's prefab package
        compose = true
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            // Must match a directory under $ANDROID_SDK/cmake/. Android Studio
            // installed 4.1.2 by default. If AGP refuses this version, install
            // "CMake 3.22.1" from SDK Tools and change this line -- that is the
            // conservative pairing for AGP 8.x.
            version = "4.1.2"
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = false
            // Signed with the debug key purely so a release build can be installed
            // for testing. Performance must only ever be judged from a release
            // build -- native code is unoptimised in debug and will glitch.
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            // Native debug builds are unoptimised and WILL glitch. Always judge
            // audio performance from a release build.
            isJniDebuggable = true
        }
    }

    // ASAN ONLY: wrap.sh is honoured only when the native libraries are
    // EXTRACTED to disk, and AGP 8 keeps them compressed in the APK by default
    // -- which fails the install outright with "Failed to extract native
    // libraries". Guarded, so the shipping package keeps modern packaging.
    if (project.hasProperty("asan")) {
        packaging {
            jniLibs {
                useLegacyPackaging = true
            }
        }
        // The runtime and wrap.sh live in their OWN source set, not in main:
        // anything under src/main goes into EVERY variant, and a wrap.sh inside
        // lib/ is not a valid .so, so the release APK then fails to install
        // outright with "Failed to extract native libraries".
        sourceSets.getByName("debug") {
            jniLibs.srcDir("src/asan/jniLibs")
            resources.srcDir("src/asan/resources")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }
}

// --------------------------------------------------------------- DX7 banks
//
// The 33 cartridges Dexed ships with -- Dexed_01.syx plus 32 SynprezFM banks,
// 1056 voices -- are Dexed's, not ours. They live in the dexed submodule as
// assets/builtin_pgm.zip and are unpacked into the APK at build time rather
// than committed here.
//
// The copy this repository used to carry was verified byte-identical to that
// zip, all 33 of them, so nothing is lost. What is gained: the provenance is
// exact (a pinned commit of the fork, not a copy somebody once made), the
// licensing question becomes "we ship what Dexed ships, from Dexed's own tree,
// at a recorded revision", and there is no second copy left to drift.
//
// The consequence to know about: a clone that has not run tools/init_deps.sh
// builds an APK whose DX7 has only its init voice. That is correct behaviour --
// the panel says "no cartridges -- none bundled, none in the dx7 folder" -- but
// it is now reachable by a route that has nothing to do with missing banks.
//
// ON WIRING THIS UP, WHICH TOOK THREE TRIES.
//
// Adding the output as a plain assets srcDir does not work, and fails in two
// different ways. dependsOn on the asset-merge task leaves lint's model task
// consuming an undeclared output, and Gradle refuses the build. Carrying the
// dependency on a FileCollection with builtBy silences that -- but AGP resolves
// sourceSets["main"].assets to paths and drops the task dependency, so the task
// simply never runs and the APK ships with no cartridges at all. That one is
// worse, because it is silent: it only showed up in a clean clone, since a tree
// that had ever built successfully still had the files sitting in build/.
//
// addGeneratedSourceDirectory is the supported way to feed a generated
// directory to a variant, and it wires the dependency itself. It needs a task
// with a DirectoryProperty output, which is why this is a real task class
// rather than a Copy.
abstract class UnpackDx7Banks : DefaultTask() {
    // InputFiles, not InputFile: the zip is absent until the submodules are
    // checked out, and a missing @InputFile fails the build rather than
    // producing an empty directory.
    @get:InputFiles
    abstract val banksZip: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @get:Inject
    abstract val archives: ArchiveOperations

    @get:Inject
    abstract val fs: FileSystemOperations

    @TaskAction
    fun unpack() {
        val zip = banksZip.files.firstOrNull { it.isFile }
        // The .syx files go in a dx7/ subdirectory, because the app reads them
        // with assets.list("dx7").
        fs.sync {
            into(outputDir.dir("dx7"))
            if (zip != null) {
                from(archives.zipTree(zip))
            }
        }
        logger.lifecycle(
            if (zip == null) "DX7: no builtin_pgm.zip -- run tools/init_deps.sh"
            else "DX7: unpacked ${outputDir.get().dir("dx7").asFile.listFiles()?.size ?: 0} cartridges"
        )
    }
}

val unpackDx7Banks = tasks.register<UnpackDx7Banks>("unpackDx7Banks") {
    description = "Unpack Dexed's builtin DX7 cartridges into generated assets."
    banksZip.from(file("../third_party/dexed/assets/builtin_pgm.zip"))
    outputDir.set(layout.buildDirectory.dir("generated/dx7-assets"))
}

// ---------------------------------------------------- Surge XT's factory set
//
// Surge XT's own patches and wavetables (641 patches, 33 MB: wavetables,
// patches_factory, fx_presets, modulator_presets) are Surge's, from the surge
// submodule at its recorded revision, like the DX7 banks above. Surge reads
// them from a real directory, so they travel in the APK as ONE zip asset and
// the app unpacks it beside its other content the first time (EngineContent).
// Without it Surge XT was one init patch until someone ran
// tools/install_surge_data.sh over adb. The third-party sets (400 MB) stay
// that script's business.
//
// A clone without the submodule builds an APK without the zip, and Surge XT is
// its init patch again: correct, and said in the log.
abstract class PackSurgeFactory : DefaultTask() {
    @get:InputFiles
    abstract val data: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun pack() {
        val out = outputDir.get().asFile
        out.deleteRecursively()
        out.mkdirs()
        val base = data.files.firstOrNull { it.isDirectory }
        if (base == null) {
            logger.lifecycle("Surge XT: no factory data -- run tools/init_deps.sh")
            return
        }
        var count = 0
        // The same bytes from the same tree: sorted, and without the files' own times.
        ZipOutputStream(File(out, "surge-xt-core.zip").outputStream().buffered()).use { zip ->
            for (dir in listOf("wavetables", "patches_factory", "fx_presets", "modulator_presets")) {
                val top = File(base, dir)
                if (!top.isDirectory) continue
                for (f in top.walkTopDown().filter { it.isFile }.sortedBy { it.relativeTo(base).invariantSeparatorsPath }) {
                    val e = ZipEntry(f.relativeTo(base).invariantSeparatorsPath)
                    e.time = 0L
                    zip.putNextEntry(e)
                    f.inputStream().use { it.copyTo(zip) }
                    zip.closeEntry()
                    count++
                }
            }
        }
        logger.lifecycle("Surge XT: packed $count factory files")
    }
}

val packSurgeFactory = tasks.register<PackSurgeFactory>("packSurgeFactory") {
    description = "Pack Surge XT's factory patches and wavetables into one generated asset."
    data.from(file("../third_party/surge/resources/data"))
    outputDir.set(layout.buildDirectory.dir("generated/surge-assets"))
}

// ------------------------------------------------------------ OB-Xf's patches
//
// The 493 patches OB-Xf ships (assets/installer/.../Patches in the obxf
// submodule, 18 categories) are OB-Xf's, at its recorded revision, like the DX7
// banks and Surge's set above. One zip asset, unpacked by the app into its own
// storage (EngineContent.startObxf); names inside are "Category/Name.fxp", which
// is what a song stores without the extension.
abstract class PackObxfPatches : DefaultTask() {
    @get:InputFiles
    abstract val patches: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun pack() {
        val out = outputDir.get().asFile
        out.deleteRecursively()
        out.mkdirs()
        val base = patches.files.firstOrNull { it.isDirectory }
        if (base == null) {
            logger.lifecycle("OB-Xf: no patches -- run tools/init_deps.sh")
            return
        }
        var count = 0
        ZipOutputStream(File(out, "obxf-patches.zip").outputStream().buffered()).use { zip ->
            for (f in base.walkTopDown().filter { it.isFile && it.extension == "fxp" }
                    .sortedBy { it.relativeTo(base).invariantSeparatorsPath }) {
                val e = ZipEntry(f.relativeTo(base).invariantSeparatorsPath)
                e.time = 0L
                zip.putNextEntry(e)
                f.inputStream().use { it.copyTo(zip) }
                zip.closeEntry()
                count++
            }
        }
        logger.lifecycle("OB-Xf: packed $count patches")
    }
}

val packObxfPatches = tasks.register<PackObxfPatches>("packObxfPatches") {
    description = "Pack OB-Xf's factory patches into one generated asset."
    patches.from(file("../third_party/obxf/assets/installer/Surge Synth Team/OB-Xf/Patches"))
    outputDir.set(layout.buildDirectory.dir("generated/obxf-assets"))
}

// ------------------------------------------------------------- amsynth's banks
//
// The 28 banks amsynth ships (data/banks, 3,482 presets; GPL-2-or-later with
// the rest of amsynth, per its own debian/copyright), as one zip, unpacked by
// EngineContent.startAmsynth like OB-Xf's patches.
abstract class PackAmsynthBanks : DefaultTask() {
    @get:InputFiles
    abstract val banks: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun pack() {
        val out = outputDir.get().asFile
        out.deleteRecursively()
        out.mkdirs()
        val base = banks.files.firstOrNull { it.isDirectory }
        if (base == null) {
            logger.lifecycle("amsynth: no banks -- run tools/init_deps.sh")
            return
        }
        var count = 0
        ZipOutputStream(File(out, "amsynth-banks.zip").outputStream().buffered()).use { zip ->
            for (f in base.listFiles { f -> f.isFile && f.extension == "bank" }.orEmpty().sortedBy { it.name }) {
                val e = ZipEntry(f.name)
                e.time = 0L
                zip.putNextEntry(e)
                f.inputStream().use { it.copyTo(zip) }
                zip.closeEntry()
                count++
            }
        }
        logger.lifecycle("amsynth: packed $count banks")
    }
}

val packAmsynthBanks = tasks.register<PackAmsynthBanks>("packAmsynthBanks") {
    description = "Pack amsynth's factory banks into one generated asset."
    banks.from(file("../third_party/amsynth/data/banks"))
    outputDir.set(layout.buildDirectory.dir("generated/amsynth-assets"))
}

// --------------------------------------------------------------- Aeolus's stops
//
// The stop definitions of Aeolus' default organ (third_party/aeolus-stops, the
// .ae0 files; GPL-2-or-later per Debian's packaging), as one zip, unpacked by
// EngineContent.startAeolus. The organ's waves are computed from them on the
// device; its layout is compiled in (tools/gen_aeolus.py).
abstract class PackAeolusStops : DefaultTask() {
    @get:InputFiles
    abstract val stops: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun pack() {
        val out = outputDir.get().asFile
        out.deleteRecursively()
        out.mkdirs()
        val base = stops.files.firstOrNull { it.isDirectory }
        if (base == null) {
            logger.lifecycle("Aeolus: no stops -- run tools/init_deps.sh")
            return
        }
        var count = 0
        ZipOutputStream(File(out, "aeolus-stops.zip").outputStream().buffered()).use { zip ->
            for (f in base.listFiles { f -> f.isFile && f.extension == "ae0" }.orEmpty().sortedBy { it.name }) {
                val e = ZipEntry(f.name)
                e.time = 0L
                zip.putNextEntry(e)
                f.inputStream().use { it.copyTo(zip) }
                zip.closeEntry()
                count++
            }
        }
        logger.lifecycle("Aeolus: packed $count stops")
    }
}

val packAeolusStops = tasks.register<PackAeolusStops>("packAeolusStops") {
    description = "Pack Aeolus's stop definitions into one generated asset."
    stops.from(file("../third_party/aeolus-stops"))
    outputDir.set(layout.buildDirectory.dir("generated/aeolus-assets"))
}

// ------------------------------------------------------ FluidSynth's own font
//
// The SoundFont FluidSynth ships (third_party/fluidsynth/sf2): Vintage Dreams
// Waves v2, Ian Wilson, freeware -- redistributable unaltered and with its
// copyright notice, so the original .sf2 (not the .sf3, a conversion) and the
// notice, renamed to sit beside it. Seeded by EngineContent.startFluid.
abstract class CopyFluidFactory : DefaultTask() {
    @get:InputFiles
    abstract val sf2: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @get:Inject
    abstract val fs: FileSystemOperations

    @TaskAction
    fun copy() {
        val base = sf2.files.firstOrNull { it.isDirectory }
        fs.sync {
            into(outputDir.dir("soundfonts"))
            if (base != null) {
                from(File(base, "VintageDreamsWaves-v2.sf2"))
                from(File(base, "COPYRIGHT.txt")) { rename { "VintageDreamsWaves-v2 COPYRIGHT.txt" } }
            }
        }
        logger.lifecycle(if (base == null) "FluidSynth: no font -- run tools/init_deps.sh" else "FluidSynth: its own font copied")
    }
}

val copyFluidFactory = tasks.register<CopyFluidFactory>("copyFluidFactory") {
    description = "Copy FluidSynth's own SoundFont and its notice into generated assets."
    sf2.from(file("../third_party/fluidsynth/sf2"))
    outputDir.set(layout.buildDirectory.dir("generated/fluid-assets"))
}

// ------------------------------------------------------- setBfree's programs
//
// setBfree's own program files (pgm/default.pgm, pgm/popular.pgm; GPL-2-or-later
// with setBfree), read on the device by setBfree's own parser and offered as
// presets after our nine registrations (SetBfreeNode::loadPrograms).
abstract class CopySetBfreePrograms : DefaultTask() {
    @get:InputFiles
    abstract val pgm: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @get:Inject
    abstract val fs: FileSystemOperations

    @TaskAction
    fun copy() {
        val base = pgm.files.firstOrNull { it.isDirectory }
        fs.sync {
            into(outputDir.dir("setbfree"))
            if (base != null) from(File(base, "default.pgm"), File(base, "popular.pgm"))
        }
        logger.lifecycle(if (base == null) "setBfree: no programs -- run tools/init_deps.sh" else "setBfree: its programs copied")
    }
}

val copySetBfreePrograms = tasks.register<CopySetBfreePrograms>("copySetBfreePrograms") {
    description = "Copy setBfree's own program files into generated assets."
    pgm.from(file("../third_party/setbfree/pgm"))
    outputDir.set(layout.buildDirectory.dir("generated/setbfree-assets"))
}

androidComponents {
    onVariants { variant ->
        variant.sources.assets?.addGeneratedSourceDirectory(copySetBfreePrograms) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(copyFluidFactory) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(packAeolusStops) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(packAmsynthBanks) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(unpackDx7Banks) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(packSurgeFactory) { it.outputDir }
        variant.sources.assets?.addGeneratedSourceDirectory(packObxfPatches) { it.outputDir }
    }
}

dependencies {
    implementation("com.google.oboe:oboe:1.9.3")
    implementation(project(":model"))

    // The new UI. All Apache-2.0 and free software, fine for F-Droid (I18.3).
    implementation(platform("androidx.compose:compose-bom:2024.12.01"))
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.activity:activity-compose:1.9.3")
}
