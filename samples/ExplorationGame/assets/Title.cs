using MuDX.Scripting;

// タイトル画面: Spaceキーでフィールドへ遷移する。
public class Title : ScriptBehaviour
{
    public override void OnStart()
    {
        Debug.Log("Title: press Space to start");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Scene.Load("scenes/field.json");
        }
    }
}
