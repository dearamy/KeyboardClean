// swift-tools-version: 6.0

import Foundation
import PackageDescription

let rawRootName = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .deletingLastPathComponent()
    .lastPathComponent
let rootPackageIdentity = rawRootName.hasSuffix(".git")
    ? String(rawRootName.dropLast(4))
    : rawRootName

let package = Package(
    name: "KeyboardCleanScreenCare",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "KeyboardCleanScreenCare", targets: ["KeyboardCleanScreenCare"])
    ],
    dependencies: [
        .package(path: "..")
    ],
    targets: [
        .executableTarget(
            name: "KeyboardCleanScreenCare",
            dependencies: [
                .product(name: "KeyboardCleanCore", package: rootPackageIdentity)
            ]
        ),
        .testTarget(
            name: "KeyboardCleanScreenCareTests",
            dependencies: [
                "KeyboardCleanScreenCare",
                .product(name: "KeyboardCleanCore", package: rootPackageIdentity)
            ]
        )
    ],
    swiftLanguageModes: [.v5]
)
