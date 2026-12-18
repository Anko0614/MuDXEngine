using MuDX.Scripting;

// クリア画面: タイトルボタンまたはSpaceキーでタイトルへ戻る。
public class Clear : ScriptBehaviour
{
    public override void OnUpdate(float deltaTime)
    {
        if (Input.GetKeyDown(KeyCode.Space))
        {
            Scene.Load("scenes/title.json");
        }
    }

    public override void OnUiButtonClick(Entity button)
    {
        if (button.Name == "Title Button")
        {
            Scene.Load("scenes/title.json");
        }
    }
}
