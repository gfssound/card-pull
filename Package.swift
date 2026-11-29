// swift-tools-version:5.7
import PackageDescription

let package = Package(
    name: "CardPull",
    platforms: [.macOS(.v13)],
    products: [
        .executable(name: "CardPullApp", targets: ["CardPullApp"]),
        .executable(name: "cardpull", targets: ["cardpull"]),
    ],
    targets: [
        .target(
            name: "CardPullCore",
            path: "Sources/CardPullCore",
            cSettings: [.define("_DEFAULT_SOURCE")]
        ),
        .executableTarget(
            name: "cardpull",
            dependencies: ["CardPullCore"],
            path: "Sources/cardpull"
        ),
        .executableTarget(
            name: "CardPullApp",
            dependencies: ["CardPullCore"],
            path: "Sources/CardPullApp"
        ),
    ]
)
