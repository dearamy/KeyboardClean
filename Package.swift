// swift-tools-version: 6.0

import PackageDescription

let package = Package(
    name: "KeyboardClean",
    platforms: [.macOS(.v13)],
    targets: [
        .target(name: "TouchBarBridge", linkerSettings: [.linkedFramework("AppKit")]),
        .executableTarget(name: "KeyboardClean", dependencies: ["TouchBarBridge"]),
        .testTarget(name: "KeyboardCleanTests", dependencies: ["KeyboardClean"])
    ],
    swiftLanguageModes: [.v5]
)
