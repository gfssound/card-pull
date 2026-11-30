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
        // LAME 3.100 MP3 encoder (LGPL v2; see Sources/LAME/COPYING).
        .target(
            name: "LAME",
            path: "Sources/LAME",
            exclude: ["COPYING", "README.LAME"],
            sources: ["src"],
            publicHeadersPath: "include",
            cSettings: [.define("HAVE_CONFIG_H"), .headerSearchPath("src")]
        ),
        .target(
            name: "CardPullCore",
            dependencies: ["LAME"],
            path: "Sources/CardPullCore",
            cSettings: [.define("_DEFAULT_SOURCE")],
            linkerSettings: [.linkedFramework("AudioToolbox"), .linkedFramework("CoreFoundation")]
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
