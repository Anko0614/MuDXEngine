using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Loader;

namespace MuDX.Scripting;

/// <summary>
/// ネイティブホスト（C++）から呼ばれる入口。
/// スクリプトアセンブリの読み込みと、各スクリプトへのコールバック配送を行う。
/// スクリプト側の例外はここで捕捉し、該当スクリプトだけ無効化する。
/// </summary>
public static unsafe class Host
{
    private sealed class BehaviourEntry
    {
        public required ScriptBehaviour Behaviour;
        public bool Disabled;
    }

    /// <summary>スクリプト用のアンロード可能ロードコンテキスト（Stopで読み直せるようにする）。</summary>
    private sealed class ScriptLoadContext : AssemblyLoadContext
    {
        public ScriptLoadContext() : base("GameScripts", isCollectible: true)
        {
        }

        protected override Assembly? Load(AssemblyName assemblyName)
        {
            // MuDX.Scripting は既定コンテキストのものを共有する（型の同一性を保つ）。
            return null;
        }
    }

    private static ScriptLoadContext? _context;
    private static Assembly? _scriptAssembly;
    private static Dictionary<string, Type> _behaviourTypes = new();
    private static readonly Dictionary<int, BehaviourEntry> _behaviours = new();
    private static int _nextHandle = 1;

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static void Initialize(IntPtr api)
    {
        Native.Initialize((NativeApiTable*)api);
        // 依存DLL（Roslynなど）が見つからない場合に MuDX.Scripting の隣を探す。
        AssemblyLoadContext.Default.Resolving += ResolveFromScriptingDirectory;
    }

    private static Assembly? ResolveFromScriptingDirectory(AssemblyLoadContext context, AssemblyName name)
    {
        string? directory = Path.GetDirectoryName(typeof(Host).Assembly.Location);
        if (string.IsNullOrEmpty(directory))
        {
            return null;
        }
        string candidate = Path.Combine(directory, name.Name + ".dll");
        return File.Exists(candidate) ? context.LoadFromAssemblyPath(candidate) : null;
    }

    /// <summary>.csファイル一覧（改行区切り）をコンパイルする。成功で0。</summary>
    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CompileScripts(byte* fileListUtf8, byte* outputPathUtf8)
    {
        try
        {
            string fileList = Native.FromUtf8(fileListUtf8);
            string outputPath = Native.FromUtf8(outputPathUtf8);
            string[] paths = fileList.Split('\n', StringSplitOptions.RemoveEmptyEntries);
            return ScriptCompiler.Compile(paths, outputPath) ? 0 : 1;
        }
        catch (Exception ex)
        {
            Native.LogError($"Script compile failed: {ex}");
            return 1;
        }
    }

    /// <summary>コンパイル済みスクリプトアセンブリを読み込む。成功で0。</summary>
    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int LoadScripts(byte* assemblyPathUtf8)
    {
        try
        {
            UnloadScriptsInternal();
            string assemblyPath = Native.FromUtf8(assemblyPathUtf8);
            _context = new ScriptLoadContext();
            // ファイルを直接マップすると、シーン遷移時の再コンパイルで同じファイルを
            // 上書きできなくなるため、バイト列から読み込む。
            byte[] assemblyBytes = File.ReadAllBytes(assemblyPath);
            // pdbも一緒に読み込むと、実行時例外のスタックトレースにファイル・行が入る。
            string pdbPath = Path.ChangeExtension(assemblyPath, ".pdb");
            Assembly assembly = File.Exists(pdbPath)
                ? _context.LoadFromStream(new MemoryStream(assemblyBytes),
                    new MemoryStream(File.ReadAllBytes(pdbPath)))
                : _context.LoadFromStream(new MemoryStream(assemblyBytes));
            _scriptAssembly = assembly;
            _behaviourTypes = new Dictionary<string, Type>();
            foreach (Type type in assembly.GetTypes())
            {
                if (type is { IsAbstract: false, IsClass: true } &&
                    typeof(ScriptBehaviour).IsAssignableFrom(type))
                {
                    _behaviourTypes[type.Name] = type;
                }
            }
            return 0;
        }
        catch (Exception ex)
        {
            Native.LogError($"Script load failed: {ex}");
            return 1;
        }
    }

    /// <summary>エンティティへスクリプトを付ける。戻り値はハンドル（失敗で-1）。</summary>
    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CreateBehaviour(uint entityId, byte* classNameUtf8)
    {
        try
        {
            string className = Native.FromUtf8(classNameUtf8);
            if (!_behaviourTypes.TryGetValue(className, out Type? type))
            {
                Native.LogError(
                    $"Script class '{className}' not found. The class name must match the .cs file name.");
                return -1;
            }
            var behaviour = (ScriptBehaviour)Activator.CreateInstance(type)!;
            behaviour.Entity = Entity.FromId(entityId);
            int handle = _nextHandle++;
            _behaviours[handle] = new BehaviourEntry { Behaviour = behaviour };
            return handle;
        }
        catch (Exception ex)
        {
            string message = $"Script create failed: {ex}";
            if (TryExtractScriptSource(ex, out string? sourcePath, out int line, out int column))
            {
                Native.LogWithSource(message, sourcePath, line, column, 2);
            }
            else
            {
                Native.LogError(message);
            }
            return -1;
        }
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CallStart(int handle) => Call(handle, b => b.OnStart());

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CallUpdate(int handle, float deltaTime) => Call(handle, b => b.OnUpdate(deltaTime));

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CallCollision(int handle, uint otherId, int isTrigger)
    {
        return Call(handle, b =>
        {
            Entity other = Entity.FromId(otherId);
            if (isTrigger != 0)
            {
                b.OnTrigger(other);
            }
            else
            {
                b.OnCollision(other);
            }
        });
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static int CallUiClick(int handle, uint buttonId) =>
        Call(handle, b => b.OnUiButtonClick(Entity.FromId(buttonId)));

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static void DestroyBehaviour(int handle)
    {
        _behaviours.Remove(handle);
    }

    [UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]
    public static void UnloadScripts()
    {
        UnloadScriptsInternal();
    }

    private static void UnloadScriptsInternal()
    {
        _behaviours.Clear();
        _behaviourTypes.Clear();
        _scriptAssembly = null;
        if (_context != null)
        {
            _context.Unload();
            _context = null;
            // アンロードを進める（次回の読み込みで同名アセンブリを再ロードできるように）。
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
    }

    /// <summary>スクリプト呼び出しの共通処理。例外時は無効化して1を返す。</summary>
    private static int Call(int handle, Action<ScriptBehaviour> action)
    {
        if (!_behaviours.TryGetValue(handle, out BehaviourEntry? entry) || entry.Disabled)
        {
            return 0;
        }
        try
        {
            action(entry.Behaviour);
            return 0;
        }
        catch (Exception ex)
        {
            entry.Disabled = true;
            string message = $"Script error ({entry.Behaviour.Name}): {ex}";
            // スタックトレースから最初のユーザースクリプト位置を取り出せれば発生源にする。
            if (TryExtractScriptSource(ex, out string? sourcePath, out int line, out int column))
            {
                Native.LogWithSource(message, sourcePath, line, column, 2);
            }
            else
            {
                Native.LogError(message);
            }
            return 1;
        }
    }

    /// <summary>
    /// 例外のスタックトレースから、ユーザースクリプト側の最初の位置を取り出す。
    /// 候補は宣言アセンブリがスクリプトアセンブリ（GameScripts）のフレームだけに
    /// 限定する。ライブラリ内部で発生した例外でも、スクリプト側の呼び出し位置を
    /// 指せるようにするため。pdbが読み込まれていない場合は false を返す。
    /// </summary>
    private static bool TryExtractScriptSource(Exception ex, out string? sourcePath,
        out int line, out int column)
    {
        sourcePath = null;
        line = 0;
        column = 0;
        // Activator 経由のコンストラクタ例外や静的初期化例外は包まれて届くため、
        // 内側の例外を辿ってから抽出する。
        Exception current = ex;
        while ((current is TargetInvocationException || current is TypeInitializationException) &&
               current.InnerException != null)
        {
            current = current.InnerException;
        }
        var trace = new System.Diagnostics.StackTrace(current, true);
        System.Diagnostics.StackFrame[] frames = trace.GetFrames();
        for (int i = 0; i < frames.Length; i++)
        {
            System.Diagnostics.StackFrame frame = frames[i];
            System.Reflection.MethodBase? method = frame.GetMethod();
            if (method == null || method.DeclaringType == null ||
                method.DeclaringType.Assembly != _scriptAssembly)
            {
                continue;
            }
            string? fileName = frame.GetFileName();
            if (string.IsNullOrEmpty(fileName) ||
                !fileName.EndsWith(".cs", StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }
            sourcePath = fileName;
            line = frame.GetFileLineNumber();
            column = frame.GetFileColumnNumber();
            return line > 0;
        }
        return false;
    }
}
