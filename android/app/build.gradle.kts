import java.security.MessageDigest

plugins {
    id("com.android.application")
}

val repoRoot: File = rootProject.projectDir.parentFile
val depsRoot = File(repoRoot, "deps")
val sdlSource = File(depsRoot, "SDL2-2.32.10")

abstract class StageBundle : DefaultTask() {
    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val resources: DirectoryProperty

    @get:InputFiles
    @get:PathSensitive(PathSensitivity.NAME_ONLY)
    abstract val extras: ConfigurableFileCollection

    @get:OutputDirectory
    abstract val outputDir: DirectoryProperty

    @TaskAction
    fun stage() {
        val bundle = outputDir.get().asFile.resolve("bundle")
        bundle.deleteRecursively()
        bundle.mkdirs()
        val source = resources.get().asFile
        val files = sortedMapOf<String, File>()
        for (folder in listOf("fonts", "i18n", "certs", "licenses")) {
            source.resolve(folder).walkTopDown().filter { it.isFile }.forEach {
                files[it.relativeTo(source).invariantSeparatorsPath] = it
            }
        }
        extras.files.forEach { files[it.name] = it }
        val digest = MessageDigest.getInstance("SHA-256")
        for ((name, file) in files) {
            val target = bundle.resolve(name)
            target.parentFile.mkdirs()
            if (name == "i18n/en.json") {
                target.writeText(file.readText().replace("console", "phone").replace("PS4", "phone"))
            } else {
                file.copyTo(target, overwrite = true)
            }
            digest.update(name.toByteArray())
            digest.update(target.readBytes())
        }
        val stamp = digest.digest().joinToString("") { "%02x".format(it) }
        bundle.resolve("manifest.txt").writeText(stamp + "\n" + files.keys.joinToString("\n") + "\n")
    }
}

val stageBundle = tasks.register<StageBundle>("stageBundle") {
    resources.set(File(repoRoot, "resources"))
    extras.from(File(repoRoot, "THIRD_PARTY_LICENSES"), File(repoRoot, "CHANGELOG.md"))
    outputDir.set(layout.buildDirectory.dir("generated/bundle"))
}

android {
    namespace = "personal.playtube.android"
    compileSdk {
        version = release(37) {
            minorApiLevel = 2
        }
    }
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "personal.playtube.android"
        minSdk = 30
        targetSdk = 36
        versionCode = 6
        versionName = "1.8.1-a6"
        ndk {
            abiFilters += (findProperty("abis") as String? ?: "arm64-v8a,x86_64").split(",")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DPLAYTUBE_DEPS_ROOT=${depsRoot.invariantSeparatorsPath}",
                    "-DPLAYTUBE_SDL2_SOURCE=${sdlSource.invariantSeparatorsPath}",
                )
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = File(repoRoot, "CMakeLists.txt")
            version = "3.31.6"
        }
    }

    sourceSets {
        getByName("main") {
            java.srcDir(File(sdlSource, "android-project/app/src/main/java"))
            jniLibs.srcDir(File(depsRoot, "jniLibs"))
        }
    }

    buildTypes {
        debug {
            externalNativeBuild {
                cmake {
                    arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
                }
            }
        }
        release {
            isMinifyEnabled = false
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            pickFirsts += "**/*.so"
        }
    }

    lint {
        abortOnError = false
        checkReleaseBuilds = false
    }
}

androidComponents {
    onVariants { variant ->
        variant.sources.assets?.addGeneratedSourceDirectory(stageBundle, StageBundle::outputDir)
    }
}
