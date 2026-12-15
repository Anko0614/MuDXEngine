using MuDX.Scripting;

// クリア画面: Spaceキーでタイトルへ戻る。
public class Clear : ScriptBehaviour
{
    public override void OnStart()
    {
        Debug.Log("Clear! Press Space to return to the title");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Scene.Load("scenes/title.json");
        }
    }
}
