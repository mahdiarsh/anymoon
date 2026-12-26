// swift-tools-version: 5.10
import Foundation
import PackageDescription

let localWebRTCPath = ProcessInfo.processInfo.environment["ANYMOON_WEBRTC_LOCAL_PATH"]

var packageDeps: [Package.Dependency] = []
var packageTargets: [Target] = []
let webrtcDep: Target.Dependency

func resolveBinaryTargetPath(_ rawPath: String) -> String {
    guard rawPath.hasPrefix("/") else { return rawPath }
    let baseComponents = URL(fileURLWithPath: #filePath).deletingLastPathComponent().standardizedFileURL.pathComponents
    let targetComponents = URL(fileURLWithPath: rawPath).standardizedFileURL.pathComponents
    var common = 0
    while common < baseComponents.count && common < targetComponents.count && baseComponents[common] == targetComponents[common] {
        common += 1
    }
    let up = Array(repeating: "..", count: baseComponents.count - common)
    let down = targetComponents[common...]
    return (up + down).joined(separator: "/")
}

if let localWebRTCPath, !localWebRTCPath.isEmpty {
    packageTargets.append(.binaryTarget(name: "WebRTC", path: resolveBinaryTargetPath(localWebRTCPath)))
    webrtcDep = "WebRTC"
} else {
    packageDeps.insert(.package(url: "https://github.com/stasel/WebRTC.git", exact: "158.0.0"), at: 0)
    webrtcDep = .product(name: "WebRTC", package: "WebRTC")
}

let moonrtcRoot = URL(fileURLWithPath: #filePath)
    .deletingLastPathComponent()
    .deletingLastPathComponent()
    .appendingPathComponent("moonrtc")
    .standardizedFileURL
    .path

func isMbedTLS3Prefix(_ prefix: String) -> Bool {
    let fm = FileManager.default
    let buildInfoPath = "\(prefix)/include/mbedtls/build_info.h"
    let libPath = "\(prefix)/lib/libmbedtls.a"
    guard fm.fileExists(atPath: libPath),
          let contents = try? String(contentsOfFile: buildInfoPath, encoding: .utf8) else {
        return false
    }
    return contents.range(of: #"#define\s+MBEDTLS_VERSION_MAJOR\s+3\b"#, options: .regularExpression) != nil
}

var mbedtlsCandidates: [String] = []
if let envMbedtlsPrefix = ProcessInfo.processInfo.environment["MOONRTC_MBEDTLS_PREFIX"],
   !envMbedtlsPrefix.isEmpty {
    mbedtlsCandidates.append(envMbedtlsPrefix)
}
mbedtlsCandidates.append(contentsOf: [
    "\(moonrtcRoot)/.deps/mbedtls-min",
    "/opt/homebrew/opt/mbedtls@3",
    "/usr/local/opt/mbedtls@3",
    "/opt/homebrew/opt/mbedtls",
    "/usr/local/opt/mbedtls"
])
let mbedtlsPrefix = mbedtlsCandidates.first(where: isMbedTLS3Prefix)
    ?? mbedtlsCandidates.first(where: { FileManager.default.fileExists(atPath: "\($0)/lib/libmbedtls.a") })
    ?? "/opt/homebrew/opt/mbedtls@3"

let dtlsServerOnly = ProcessInfo.processInfo.environment["MOONRTC_DTLS_SERVER_ONLY"] == "1"
    && FileManager.default.fileExists(atPath: "\(mbedtlsPrefix)/lib/libmbedtls_srv.a")

var cMoonRTCCFlags = [
    "-Wno-shorten-64-to-32",
    "-I\(moonrtcRoot)/include",
    "-I\(moonrtcRoot)/src",
    "-I\(mbedtlsPrefix)/include"
]
if dtlsServerOnly {
    cMoonRTCCFlags.append("-DMOONRTC_DTLS_SERVER_ONLY=1")
}
let mbedtlsSSLLib = dtlsServerOnly
    ? "\(mbedtlsPrefix)/lib/libmbedtls_srv.a"
    : "\(mbedtlsPrefix)/lib/libmbedtls.a"

packageTargets.append(contentsOf: [
    .target(
        name: "CMoonRTC",
        cSettings: [
            .unsafeFlags(cMoonRTCCFlags)
        ],
        linkerSettings: [
            .unsafeFlags([
                mbedtlsSSLLib,
                "\(mbedtlsPrefix)/lib/libmbedx509.a",
                "\(mbedtlsPrefix)/lib/libmbedcrypto.a"
            ]),
            .linkedFramework("Security"),
            .linkedFramework("CoreFoundation")
        ]
    ),
    .target(name: "RTCAudioDeviceSupport", dependencies: [webrtcDep]),
    .target(name: "VirtualDisplay", linkerSettings: [.linkedFramework("CoreGraphics"), .linkedFramework("Foundation")]),
    .executableTarget(name: "AnyMoon", dependencies: ["CMoonRTC", "VirtualDisplay"]),
    .testTarget(name: "HostHTTPServerTests", dependencies: ["AnyMoon"]),
    .testTarget(name: "MediaTransportTests", dependencies: ["AnyMoon", "RTCAudioDeviceSupport", webrtcDep])
])

let package = Package(
    name: "AnyMoon",
    platforms: [.macOS(.v13)],
    products: [.executable(name: "AnyMoon", targets: ["AnyMoon"])],
    dependencies: packageDeps,
    targets: packageTargets
)
