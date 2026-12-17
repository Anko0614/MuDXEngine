using Microsoft.CodeAnalysis;
using Microsoft.CodeAnalysis.CSharp;
using Microsoft.CodeAnalysis.Emit;
using Microsoft.CodeAnalysis.Text;
using System.Text;

namespace MuDX.Scripting;

/// <summary>ユーザースクリプト（.cs）を Roslyn で GameScripts.dll へコンパイルする。</summary>
internal static class ScriptCompiler
{
    /// <summary>
    /// 指定された .cs ファイル群をコンパイルする。
    /// エラー・警告はネイティブログへ出す。成功したら true。
    /// </summary>
    public static bool Compile(IReadOnlyList<string> sourcePaths, string outputPath)
    {
        var syntaxTrees = new List<SyntaxTree>();
        foreach (string path in sourcePaths)
        {
            string text;
            try
            {
                text = File.ReadAllText(path, Encoding.UTF8);
            }
            catch (Exception ex)
            {
                Native.LogError($"Script compile: cannot read {path}: {ex.Message}");
                return false;
            }
            syntaxTrees.Add(CSharpSyntaxTree.ParseText(
                SourceText.From(text, Encoding.UTF8),
                new CSharpParseOptions(LanguageVersion.Latest),
                path: path));
        }

        var references = new List<MetadataReference>();
        // 実行中ランタイムの標準アセンブリを参照する。
        string? trusted = AppContext.GetData("TRUSTED_PLATFORM_ASSEMBLIES") as string;
        if (!string.IsNullOrEmpty(trusted))
        {
            foreach (string assemblyPath in trusted.Split(Path.PathSeparator))
            {
                if (assemblyPath.EndsWith(".dll", StringComparison.OrdinalIgnoreCase))
                {
                    references.Add(MetadataReference.CreateFromFile(assemblyPath));
                }
            }
        }
        // MuDX.Scripting 自身（ScriptBehaviour など）。
        references.Add(MetadataReference.CreateFromFile(typeof(ScriptBehaviour).Assembly.Location));

        var compilation = CSharpCompilation.Create(
            "GameScripts",
            syntaxTrees,
            references,
            new CSharpCompilationOptions(OutputKind.DynamicallyLinkedLibrary,
                optimizationLevel: OptimizationLevel.Debug));

        string? directory = Path.GetDirectoryName(outputPath);
        if (!string.IsNullOrEmpty(directory))
        {
            Directory.CreateDirectory(directory);
        }
        string pdbPath = Path.ChangeExtension(outputPath, ".pdb");

        EmitResult result;
        using (var dllStream = new FileStream(outputPath, FileMode.Create, FileAccess.Write))
        using (var pdbStream = new FileStream(pdbPath, FileMode.Create, FileAccess.Write))
        {
            result = compilation.Emit(dllStream, pdbStream);
        }

        foreach (Diagnostic diagnostic in result.Diagnostics)
        {
            if (diagnostic.Severity is not (DiagnosticSeverity.Error or DiagnosticSeverity.Warning))
            {
                continue;
            }
            string message = FormatDiagnostic(diagnostic);
            int level = diagnostic.Severity == DiagnosticSeverity.Error ? 2 : 1;
            if (diagnostic.Location.IsInSource)
            {
                // 発生源付きで出し、エディタのConsoleから該当行へジャンプできるようにする。
                FileLinePositionSpan span = diagnostic.Location.GetLineSpan();
                Native.LogWithSource(message, span.Path,
                    span.StartLinePosition.Line + 1, span.StartLinePosition.Character + 1, level);
            }
            else
            {
                Native.LogWithSource(message, null, 0, 0, level);
            }
        }
        return result.Success;
    }

    private static string FormatDiagnostic(Diagnostic diagnostic)
    {
        if (diagnostic.Location.IsInSource)
        {
            FileLinePositionSpan span = diagnostic.Location.GetLineSpan();
            return $"{span.Path}({span.StartLinePosition.Line + 1},{span.StartLinePosition.Character + 1}): " +
                   $"{diagnostic.Severity.ToString().ToLowerInvariant()} {diagnostic.Id}: {diagnostic.GetMessage()}";
        }
        return $"{diagnostic.Severity.ToString().ToLowerInvariant()} {diagnostic.Id}: {diagnostic.GetMessage()}";
    }
}
