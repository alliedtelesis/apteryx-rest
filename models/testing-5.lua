local apteryx = require('apteryx')

local function add_user(input)
    if input.name == nil or input.age == nil then
        return false, "name and age are required"
    end
    if apteryx.get("/t5/users/" .. input.name) then
        return false, { code = "exists", message = "user exists" }, 409
    end
    apteryx.set("/t5/users/" .. input.name, input.age)
    return true
end

local function get_user(input)
    local age = input.name and apteryx.get("/t5/users/" .. input.name)
    if age == nil then
        return false, { code = "not-found" }, 404
    end
    return { name = input.name, age = age }
end

return {
    { path="/operations/t5:add-user", methods={"POST"}, handler=add_user },
    { path="/operations/t5:get-user", methods={"POST"}, handler=get_user },
}
