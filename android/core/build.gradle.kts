// UNVERIFIED: see settings.gradle.kts. Pure Kotlin/JVM library: no Android dependency.
plugins {
    kotlin("jvm") version "2.0.21"
}

repositories { mavenCentral() }

kotlin { jvmToolchain(17) }

dependencies {
    api(project(":protocol"))
}

// Plain main() tests (no JUnit). Needs the firmware simulator (`make build/lev_sim`) for one check.
tasks.register<JavaExec>("coreTests") {
    classpath = sourceSets["test"].runtimeClasspath
    mainClass.set("io.github.deepanharsha.lev.core.CoreTestMainKt")
    args(
        rootProject.projectDir.resolve("protocol/src/test/resources/vectors.tsv").path,
        rootProject.projectDir.resolve("../build/lev_sim").path,
    )
}
tasks.named("check") { dependsOn("coreTests") }
