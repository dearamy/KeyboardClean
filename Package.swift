// swift-tools-version: 6.0

import PackageDescription

let package = Package(
    name: "KeyboardClean",
    platforms: [.macOS(.v13)],
    products: [
        .library(name: "KeyboardCleanCore", targets: ["KeyboardCleanCore"]),
        .executable(name: "KeyboardClean", targets: ["KeyboardClean"])
    ],
    targets: [
        .target(name: "KeyboardCleanCore"),
        .target(name: "TouchBarBridge", linkerSettings: [.linkedFramework("AppKit")]),
        .executableTarget(
            name: "KeyboardClean",
            dependencies: ["KeyboardCleanCore", "TouchBarBridge"]
        ),
        .testTarget(
            name: "KeyboardCleanCoreTests",
            dependencies: ["KeyboardCleanCore"]
        ),
        .testTarget(
            name: "KeyboardCleanTests",
            dependencies: ["KeyboardClean", "KeyboardCleanCore"]
        )
    ],
    swiftLanguageModes: [.v5]
)
