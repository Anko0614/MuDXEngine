-- プレイヤー移動のサンプルスクリプト。
-- 使い方: エンティティに Collider + Rigidbody + このスクリプトを付け、
-- 地面にも Collider を付けて Play する。
-- WASD: 移動 / Space: ジャンプ

local speed = 5.0
local jumpPower = 6.5

function on_start()
    log(self.name .. " ready")
end

function on_update(dt)
    local vx, vy, vz = self:get_velocity()
    local mx, mz = 0.0, 0.0
    if input.is_key_down("W") then mz = mz + 1.0 end
    if input.is_key_down("S") then mz = mz - 1.0 end
    if input.is_key_down("D") then mx = mx + 1.0 end
    if input.is_key_down("A") then mx = mx - 1.0 end
    self:set_velocity(mx * speed, vy, mz * speed)
    if input.is_key_pressed("Space") then
        self:set_velocity(mx * speed, jumpPower, mz * speed)
    end
end
