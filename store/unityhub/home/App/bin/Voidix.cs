// For Claude Code: checks, builds, plays and photographs the project without a window. Used by ~/Unity/start run|build|shot|test.
// Lines that start with "> " are shown in Terminal; everything is in Logs/run.log. Not part of the built game (it is in an Editor folder).
using System;
using System.IO;
using System.Linq;
using UnityEditor;
using UnityEditor.AssetImporters;
using UnityEditor.Build.Reporting;
using UnityEditor.SceneManagement;
using UnityEngine;
using UnityEngine.Rendering;

public static class Voidix
{
    static string[] Args
    {
        get { var a = Environment.GetCommandLineArgs(); int i = Array.IndexOf(a, "-args"); return i < 0 ? new string[0] : a.Skip(i + 1).ToArray(); }
    }
    static string Arg(int i, string otherwise) => Args.Length > i && Args[i] != "" ? Args[i] : otherwise;
    static void Say(string s) => Console.WriteLine("> " + s);

    static string[] Scenes()
    {
        var s = EditorBuildSettings.scenes.Where(x => x.enabled && File.Exists(x.path)).Select(x => x.path).ToArray();
        return s.Length > 0 ? s : AssetDatabase.FindAssets("t:Scene", new[] { "Assets" }).Select(AssetDatabase.GUIDToAssetPath).ToArray();
    }

    /// Only compiles (Unity stops with the errors before it gets here).
    public static void Check() => Say("compiles, " + Scenes().Length + " scene(s): " + string.Join(", ", Scenes()));

    /// Build/NAME (Linux). NAME is the project's folder.
    public static void Build()
    {
        string name = Path.GetFileName(Directory.GetCurrentDirectory());
        var r = BuildPipeline.BuildPlayer(Scenes(), "Build/" + name, BuildTarget.StandaloneLinux64, BuildOptions.None).summary;
        Say($"build {r.result}: Build/{name}, {r.totalErrors} errors, {r.totalSize / 1048576} MB, {r.totalTime.TotalSeconds:0} s");
        if (r.result != BuildResult.Succeeded) EditorApplication.Exit(1);
    }

    /// [SCENE] [WIDTHxHEIGHT]: what the main camera sees, without playing: Shots/scene.png
    public static void Shot()
    {
        EditorSceneManager.OpenScene(Arg(0, Scenes().First()));
        if (!Prepare(Arg(1, "1280x720"))) { EditorApplication.Exit(1); return; }
        cam.Render();
        Finish("Shots/scene.png");
    }

    // A picture takes two steps, with a frame in between while playing: menus drawn straight onto the screen are not in a camera's
    // picture, so they hang in front of the camera meanwhile, and they need a moment to be laid out again.
    static Camera cam;
    static Canvas[] ui;
    static RenderTexture rt, before;

    static bool Prepare(string size)
    {
        var wh = size.Split('x').Select(int.Parse).ToArray();
        cam = Camera.main != null ? Camera.main : UnityEngine.Object.FindFirstObjectByType<Camera>();
        if (cam == null) { Say("no camera in the scene"); return false; }
        ui = UnityEngine.Object.FindObjectsByType<Canvas>(FindObjectsSortMode.None).Where(c => c.isRootCanvas && c.renderMode == RenderMode.ScreenSpaceOverlay).ToArray();
        rt = new RenderTexture(wh[0], wh[1], 24, RenderTextureFormat.ARGB32, RenderTextureReadWrite.sRGB) { antiAliasing = 4 };
        before = cam.targetTexture;
        cam.targetTexture = rt;
        foreach (var c in ui) { c.renderMode = RenderMode.ScreenSpaceCamera; c.worldCamera = cam; c.planeDistance = cam.nearClipPlane * 1.5f; }
        Canvas.ForceUpdateCanvases();
        return true;
    }

    static void Menus(ScriptableRenderContext context, Camera c) { if (c == cam) ScriptableRenderContext.EmitGeometryForCamera(c); }

    static void Finish(string file)
    {
        Canvas.ForceUpdateCanvases();
        RenderPipelineManager.beginCameraRendering += Menus;       // (URP leaves them out of a picture that is asked for by hand)
        cam.Render();
        RenderPipelineManager.beginCameraRendering -= Menus;
        RenderTexture.active = rt;
        var t = new Texture2D(rt.width, rt.height, TextureFormat.RGB24, false);
        t.ReadPixels(new Rect(0, 0, rt.width, rt.height), 0, 0);
        RenderTexture.active = null;
        cam.targetTexture = before;
        foreach (var c in ui) if (c != null) c.renderMode = RenderMode.ScreenSpaceOverlay;
        Directory.CreateDirectory(Path.GetDirectoryName(file));
        File.WriteAllBytes(file, t.EncodeToPNG());
        UnityEngine.Object.DestroyImmediate(t);
        UnityEngine.Object.DestroyImmediate(rt);
        Say(file);
    }

    /// [SECONDS] [SCENE] [WIDTHxHEIGHT]: really plays the scene, with a picture at the start, the middle and the end
    /// (Shots/play-1..3.png). Any error or exception in the game makes it fail. (Runs on after the scripts are reloaded for playing.)
    public static void Play()
    {
        EditorSceneManager.OpenScene(Arg(1, Scenes().First()));
        SessionState.SetFloat("voidix.play", float.Parse(Arg(0, "5"), System.Globalization.CultureInfo.InvariantCulture));
        EditorApplication.isPlaying = true;
    }

    [InitializeOnLoadMethod]
    static void Continue()
    {
        float secs = SessionState.GetFloat("voidix.play", 0);
        if (!Application.isBatchMode || secs <= 0 || !EditorApplication.isPlayingOrWillChangePlaymode) return;
        int errors = 0, shot = 0, ready = -1;
        double began = 0;
        Application.logMessageReceived += (m, trace, type) =>
        {
            if (type == LogType.Log || type == LogType.Warning) return;
            if (trace.Contains("UnityEditor.") && !trace.Contains("(at Assets/")) return;      // the editor's own trouble, not the game's
            if (errors++ < 5) Say($"{type} while playing: {m} {trace.Split('\n').FirstOrDefault(l => l.Contains("Assets/"))}");
        };
        EditorApplication.update += () =>
        {
            if (!EditorApplication.isPlaying || Time.frameCount < 3) return;
            if (began == 0) began = Time.timeAsDouble;
            double t = Time.timeAsDouble - began;
            if (ready < 0 && shot < 3 && t >= secs * shot / 2.0) { if (Prepare(Arg(2, "1280x720"))) ready = Time.frameCount + 2; else shot = 3; }
            if (ready >= 0 && Time.frameCount >= ready) { Finish($"Shots/play-{++shot}.png"); ready = -1; }
            if (shot < 3) return;
            SessionState.EraseFloat("voidix.play");
            Say($"played {t:0.0} s, {Time.frameCount} frames, {errors} error(s)");
            EditorApplication.Exit(errors > 0 ? 1 : 0);
        };
    }
}

/// New models keep their own root. Otherwise Unity makes the only object of a file the root itself, and its place in the file is lost
/// (a crate that stands on the ground in Blender would sit half in it). Metal from Blender arrives as metal: Unity's own import skips it.
public class VoidixModels : AssetPostprocessor
{
    public override int GetPostprocessOrder() => 1000;       // after Unity's own
    public override uint GetVersion() => 2;

    void OnPreprocessModel()
    {
        var m = (ModelImporter)assetImporter;
        if (m.importSettingsMissing) m.preserveHierarchy = true;
    }

    void OnPreprocessMaterialDescription(MaterialDescription d, Material m, AnimationClip[] clips)
    {
        if (assetPath.EndsWith(".fbx", StringComparison.OrdinalIgnoreCase) && m.HasProperty("_Metallic") && d.TryGetProperty("ReflectionFactor", out float metal))
            m.SetFloat("_Metallic", Mathf.Clamp01(metal));
    }
}
