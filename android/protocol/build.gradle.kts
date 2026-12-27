// UNVERIFIED: see settings.gradle.kts. Pure Kotlin/JVM library: no Android dependency.
plugins {
    kotlin("jvm") version "2.0.21"
}

repositories { mavenCentral() }

kotlin { jvmToolchain(17) }

sourceSets {
    test { resources.srcDir("src/test/resources") }
}

// The tests are a plain main() (no JUnit), so they run anywhere. The simulator path is optional.
tasks.register<JavaExec>("protocolTests") {
    classpath = sourceSets["test"].runtimeClasspath
    mainClass.set("io.github.deepanharsha.lev.protocol.TestMainKt")
    val sim = rootProject.projectDir.resolve("../build/lev_sim")
    args(
        projectDir.resolve("src/test/resources/vectors.tsv").path,
        sim.path,
    )
}
tasks.named("check") { dependsOn("protocolTests") }
