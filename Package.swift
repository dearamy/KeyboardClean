// swift-tools-version: 6.0

import PackageDescription

let package = Package(
    name: "KeyboardClean",
    platforms: [.macOS(.v13)],
    targets: [
        .executableTarget(name: "KeyboardClean"),
        .testTarget(name: "KeyboardCleanTests", dependencies: ["KeyboardClean"])
    ],
    swiftLanguageModes: [.v5]
)
