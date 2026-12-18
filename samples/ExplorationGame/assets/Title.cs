using MuDX.Scripting;

// タイトル画面: スタートボタンまたはSpaceキーでフィールドへ遷移する。
public class Title : ScriptBehaviour
{
    public override void OnStart()
    {
        Debug.Log("Title: press the Start button or Space");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Scene.Load("scenes/field.json");
        }
    }

    public override void OnUiButtonClick(Entity button)
    {
        if (button.Name == "Start Button")
        {
            Scene.Load("scenes/field.json");
        }
    }
}
