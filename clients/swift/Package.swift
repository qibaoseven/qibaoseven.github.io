// swift-tools-version: 6.0
// OpenStu iOS —— SwiftPM 工程描述，供 xtool 在 Linux/Windows 上构建
//
// 原来只有 project.yml（XcodeGen），只能在 macOS + Xcode 上开工；
// 现在补一份 Package.swift，xtool 就能直接 `xtool dev` 出 ipa。
// macOS / watchOS / tvOS / visionOS 的入口暂时不并进来：
// 它们的 App 生命周期和 Shared 里的条件编译不一样，混在一个 target 里会互相打架。

import PackageDescription

let package = Package(
    name: "OpenStu",
    platforms: [
        .iOS(.v17)
    ],
    products: [
        .executable(name: "OpenStu", targets: ["OpenStu"])
    ],
    targets: [
        .executableTarget(
            name: "OpenStu",
            path: ".",
            exclude: [
                "macOS",
                "watchOS",
                "tvOS",
                "visionOS",
                "project.yml"
            ],
            sources: [
                "iOS",
                "Shared"
            ]
        )
    ]
)
