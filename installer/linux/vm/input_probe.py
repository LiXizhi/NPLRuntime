"""In-guest observations for the isolated, throwaway input test only."""
import http.client
import json
import os
import time

# Observe the original BaseContext and command handlers. Do not synthesize
# game commands here. The only interaction comes from the host test form.
PROBE = r"""local Base=commonlib.gettable("MyCompany.Aries.Game.SceneContext.BaseContext")
local command=commonlib.gettable("MyCompany.Aries.Game.CommandManager")
if not GameLogic or not GameLogic.options or not Base.HandleGlobalKey or not command.RunCommand then return {ready=false} end
if not Base.__vmTest then
 local t={count=0}
 Base.__vmTest=t
 local f=Base.HandleGlobalKey
 local combo={DIK_ESCAPE="esc",DIK_F="find",DIK_G="mode",DIK_P="stop"}
 Base.HandleGlobalKey=function(self,e,...)
  local r=f(self,e,...)
  if combo[e.keyname] and (e.ctrl_pressed or e.keyname=="DIK_ESCAPE") and e:isAccepted() then
   t.last=combo[e.keyname]..(e.ctrl_pressed and "+ctrl" or "")..(e.shift_pressed and "+shift" or "")
   t.count=t.count+1
  end
  return r
 end
 local k=command.RunCommand
 command.RunCommand=function(self,s,...)
  if s=="/stop" or s=="/menu window.find" then t.action=s end
  return k(self,s,...)
 end
end
local a=ParaCamera.GetAttributeObject()
local p=ParaUI.IsKeyPressed
local d=DIK_SCANCODE
return {world=ParaWorld.GetWorldDirectory(),mode=GameLogic.GameMode:GetMode(),movement={ParaScene.GetPlayer():GetPosition()},cam={ParaCamera.GetEyePos()},shiftY=a:GetField("LookAtShiftY",0),action=Base.__vmTest,mod={p(d.DIK_LCONTROL),p(d.DIK_LSHIFT),p(d.DIK_LMENU)},cursor={ParaUI.GetMousePosition()}}"""


def call(action, **params):
    client = http.client.HTTPConnection('127.0.0.1', 8099, timeout=30)
    try:
        client.request('POST', '/ajax/paracraft_cli',
                       json.dumps(dict(action=action, params=params)).encode(),
                       {'Content-Type': 'application/json'})
        reply = json.loads(client.getresponse().read())
        if not reply.get('ok'):
            return None
        return reply['result']
    finally:
        client.close()


def main():
    os.setgroups([])
    os.setgid(1000)
    os.setuid(1000)
    os.chdir('/home/player/.local/share/paracraft-530')
    last = None
    pictures = set()
    for _ in range(1200):
        time.sleep(.23)
        try:
            response = call('run_npl_code', code=PROBE)
            state = response and response.get('result')
            if not state or 'action' not in state:
                continue
            if last != state:
                print('QA_STATE', json.dumps(state, sort_keys=True), flush=True)
                last = state
            count = state['action']['count']
            name = {1: 'menu', 4: 'find'}.get(count)
            if not name and state['cursor'] == [830, 470]:
                name = 'game'
            if name and name not in pictures:
                time.sleep(.45)
                shot = call('screenshot', maxSide=620)
                if shot and shot.get('base64'):
                    print('QA_FRAME', name, shot['base64'], 'END_FRAME', flush=True)
                    pictures.add(name)
        except (OSError, http.client.HTTPException, ValueError):
            # During startup or shutdown the loopback server is unavailable.
            continue


if __name__ == '__main__':
    main()
