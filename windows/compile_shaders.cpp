#include "liquid_glass_shader.hpp"
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

namespace {

bool compileAndEmit(std::ofstream& out, const char* symbolName, const char* source,
                    const char* sourceName, const char* entryPoint, const char* target) {
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    const HRESULT hr = D3DCompile(source, std::strlen(source), sourceName, nullptr, nullptr,
                                  entryPoint, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
    if (FAILED(hr) || !blob) {
        std::cerr << "D3DCompile failed for " << entryPoint << " (" << target << "), hr=0x"
                  << std::hex << static_cast<unsigned long>(hr) << std::dec << '\n';
        if (err) {
            std::cerr.write(static_cast<const char*>(err->GetBufferPointer()),
                            static_cast<std::streamsize>(err->GetBufferSize()));
            std::cerr << '\n';
            err->Release();
        }
        if (blob) blob->Release();
        return false;
    }
    if (err) err->Release();

    const auto* bytes = static_cast<const unsigned char*>(blob->GetBufferPointer());
    const std::size_t size = blob->GetBufferSize();

    out << "inline constexpr unsigned char " << symbolName << "[" << size << "] = {\n";
    for (std::size_t i = 0; i < size; ++i) {
        if (i % 16 == 0) out << "    ";
        out << "0x" << std::hex << std::setw(2) << std::setfill('0') << static_cast<unsigned>(bytes[i]);
        if (i + 1 < size) out << ",";
        if (i % 16 == 15 || i + 1 == size) out << "\n";
        else out << " ";
    }
    out << std::dec << "};\n\n";
    blob->Release();
    return true;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: KeyboardCleanShaderCompiler <output_header_path>\n";
        return 1;
    }
    const std::filesystem::path outPath(argv[1]);
    std::error_code ec;
    if (outPath.has_parent_path()) {
        std::filesystem::create_directories(outPath.parent_path(), ec);
    }

    const std::filesystem::path tmpPath = outPath.string() + ".tmp";
    std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "Failed to open output file: " << tmpPath << '\n';
        return 1;
    }

    out << "#pragma once\n"
        << "// Auto-generated at build time by KeyboardCleanShaderCompiler.\n"
        << "namespace clean {\n\n";

    if (!compileAndEmit(out, "kLiquidGlassVSBytecode", clean::kLiquidGlassVertexShader,
                        "LiquidGlassVS", "VSMain", "vs_5_0")
        || !compileAndEmit(out, "kLiquidGlassPSBytecode", clean::kLiquidGlassPixelShader,
                           "LiquidGlassPS", "PSMain", "ps_5_0")) {
        out.close();
        std::filesystem::remove(tmpPath, ec);
        return 1;
    }

    out << "} // namespace clean\n";
    out.close();
    if (!out) {
        std::filesystem::remove(tmpPath, ec);
        return 1;
    }

    std::filesystem::rename(tmpPath, outPath, ec);
    if (ec) {
        std::filesystem::remove(outPath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, outPath, ec);
        if (ec) {
            std::cerr << "Failed to finalize output header: " << outPath << '\n';
            return 1;
        }
    }
    return 0;
}
