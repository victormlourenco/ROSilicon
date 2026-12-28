// swift-tools-version: 6.2
import PackageDescription

let package = Package(
    name: "ROSilicon",
    platforms: [.macOS(.v26)],
    targets: [
        .executableTarget(
            name: "ROSilicon",
            path: "Sources/ROSilicon"
        ),
        .testTarget(
            name: "ROSiliconTests",
            dependencies: ["ROSilicon"]
        )
    ]
)
