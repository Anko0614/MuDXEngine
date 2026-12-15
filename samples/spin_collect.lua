-- 回転するコインのサンプルスクリプト。
-- 使い方: コイン用エンティティに Trigger の Collider とこのスクリプトを付ける。
-- プレイヤーが触れると消えてログが出る。

function on_update(dt)
    self:rotate(0, 120 * dt, 0)
end

function on_trigger(other)
    log("Collected by " .. other.name)
    self:destroy()
end
