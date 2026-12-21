// Fireman: trials = RunCommandTrial::Run (one run per branch), command = raw CUserCmd, diagnostics = [fireman]
// MESSAGE_INFO lines.
#include "options.h"
#include "command.h"
#include "ladder_trace.h"
#include "search.h"
#include "diagnostics.h"
#include "host.h"
#include "../../prediction/run_command_trial.h"
#include <chrono>
#include <functional>
#include <string>
#undef min
#undef max
class CUserCmd;
class CCSPlayerController;
namespace movement::fireman
{
struct Status
{
    std::string reason="Idle";unsigned steps{},traces{};
};
// the binds' held state comes from botox keybinds (hold / toggle = Keybind::IsActive)
bool begin(const Options &,bool key_active,bool side_key_active,unsigned actor,unsigned sequence);
bool run(CUserCmd *,void *pawn,void *movement,CCSPlayerController *,unsigned sequence,const Options &);
bool finish(CUserCmd *);
void yield(const char *owner=nullptr);
void reset();
}
namespace movement::fireman
{
struct ExitState
{
    bool grounded{};unsigned ground_sequence{};float ground_z{};
    void observe(const prediction::State &s,unsigned sequence)
    {if(ground(s)){grounded=true;ground_sequence=sequence;ground_z=s.origin[2];}}
    bool rising(const prediction::State &s,unsigned sequence)const
    {
        return grounded&&sequence-ground_sequence<=3&&!ground(s)&&
            s.velocity[2]>20&&s.origin[2]>ground_z+.1f;
    }
};
struct Decision
{
    bool valid{};unsigned sequence{};prediction::State root{},expected{};
    Action action{};Target target{};End end=End::none;
    std::uint64_t previous_buttons{};bool rush{};
    // Render-time reprediction may be between the original start and endpoint.
    // Never extend this envelope on reapplication or across commands.
    bool compatible(const prediction::State &s,unsigned command,Vec half,Vec original_half)const
    {
        if(!valid||sequence!=command||s.tick<root.tick||s.tick>root.tick+1||
            std::abs(half.z-original_half.z)>.1f)return false;
        for(int i=0;i<3;++i)
            if(s.origin[i]<(std::min)(root.origin[i],expected.origin[i])-2||
               s.origin[i]>(std::max)(root.origin[i],expected.origin[i])+2)return false;
        return finite(s);
    }
};
inline bool rising_step(const prediction::State &before,const prediction::State &after)
{
    return !ground(after)&&after.velocity[2]>20&&after.origin[2]>before.origin[2]&&
        after.velocity[2]>=before.velocity[2]-25;
}
inline bool safe_reapplication(const Decision &d,const prediction::State &before,const prediction::State &after,Vec half)
{
    if(!finite(after))return false;
    if(!ground(before)&&before.velocity[2]>20&&d.end==End::launch)return rising_step(before,after);
    // The original full forecast already reserved root..root+1 reprediction.
    // A compatible later callback may consume that reserve, not require it twice.
    if(d.end==End::catching&&!d.rush&&d.action.jump==1&&floor_exit(d.target,half)&&ladder(after)&&
        !fastfall_catch(after,d.target,half,(std::min)(before.velocity[2],d.root.velocity[2]),0))return false;
    if(ladder(before))
    {
        // a ground jump still LADDER after = the stuck foot hop (ride_plan), never a launch
        if(ladder(after))return face_matches(after,d.target)&&after.origin[2]<=before.origin[2]+.1f;
        return (exit_ready(before,d.target,half)||ground(after))&&(launched(before,after,d.target.normal)||ground(after));
    }
    if(ladder(after))return d.end==End::catching&&face_matches(after,d.target);
    if(d.end==End::launch)return !ladder(after);
    return !ground(after)&&after.origin[2]<=before.origin[2]+.1f;
}
}
namespace movement::fireman
{
namespace
{
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point t){return std::chrono::duration<double,std::milli>(Clock::now()-t).count();}
double now(){return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();}
bool active{},side_active{},pressed_on_ladder{},was_active{},engaged{},jumped{},fault{},pending{},previous_air{};
// parked catch forecast doomed this fall -> rush (catch_plan) first until landing / attempt end
bool rush{},pending_rush{};
unsigned actor{},sequence{},previous_sequence{},plan_sequence{};
int previous_type=2;
double used{},step_cost=.025,restore_cost=.15,launch_until{},ground_since{};
std::string map;
Plan plan;
Action pending_action;
prediction::State pending_root{},pending_expected{};
std::uint64_t previous_buttons{};
Status sample;
Target left_target;
Target engaged_target;
Target locked_target;bool target_locked{};
unsigned failed_target{};
Physics physics;
bool left_valid{};
Options configured;
bool have_configuration{},previous_side{};
Decision decision;Vec decision_half;ExitState exit_state;bool pending_reapplication{};
prediction::State pending_encoding_root;std::uint64_t pending_encoding_buttons{};
Target pending_target;End pending_end=End::none;
double left_until{};
diagnostic::Row trace_row;
unsigned published_sequence{};bool have_published{};
void publish_status(const char *reason,Clock::time_point start)
{
    sample.reason=reason;used+=elapsed(start);
    if(configured.diagnostics)
    {
        trace_row.reason=reason;trace_row.steps=sample.steps;trace_row.traces=sample.traces;trace_row.milliseconds=used;
        diagnostic::journal.record(trace_row);
    }
}
void clear_plan(){plan={};pending=false;}
struct Budget
{
    Clock::time_point start=Clock::now();double prior{},cost=.025,reserve=.15;unsigned steps{};
    bool admit(int count=1)const{return count>0&&steps+unsigned(count)<=192&&elapsed(start)+prior+reserve+cost*count<2.;}
    int affordable(int cap)const{return std::clamp(int((2.-elapsed(start)-prior-reserve)/std::max(.005,cost)),0,std::min(cap,int(192-steps)));}
};
// map catalog of ladder faces (world collision interactAs=ladder): no source for it here; logged once.
void catalog_targets()
{
    static bool reported=false;
    if(!reported){reported=true;MESSAGE_INFO("[fireman] ladder catalog unavailable: native probes only");}
}
// the command's player + the commands the game has not predicted yet (replayed ahead of every trial)
struct Host {CUserCmd *cmd{};C_CSPlayerPawn *pawn{};void *movement{};CCSPlayerController *controller{};std::vector<CUserCmd *> before;};
Host host;
bool get(const void *owner,const char *type,const char *name,void *out,std::size_t size)
{
    const auto at=TrickCore::Field(type,name);
    return owner&&at&&native::copy(static_cast<const char *>(owner)+at,out,size);
}
// the State of the player as it is now (start of the command, or after a trial tick)
bool read_state(prediction::State &state)
{
    state={};void *pawn=host.pawn,*movement=host.movement;
    if(!RunCommandTrial::PredictedOrigin(host.pawn,state.origin))return false;
    if(!get(pawn,"C_BaseEntity","m_vecAbsVelocity",state.velocity,12)||!get(pawn,"C_BaseEntity","m_fFlags",&state.flags,4)||
       !get(pawn,"C_BaseEntity","m_hGroundEntity",&state.ground,4)||!get(pawn,"C_BaseEntity","m_MoveType",&state.move_type,1)||
       !get(pawn,"C_BaseEntity","m_nActualMoveType",&state.actual_move_type,1)||!get(movement,"CCSPlayer_MovementServices","m_flStamina",&state.stamina,4)||
       !get(movement,"CCSPlayer_MovementServices","m_flDuckAmount",&state.duck,4)||!get(movement,"CPlayer_MovementServices_Humanoid","m_flSurfaceFriction",&state.surface_friction,4)||
       !get(movement,"CPlayer_MovementServices","m_flCmdForwardMove",state.command_move,4)||!get(movement,"CPlayer_MovementServices","m_flCmdLeftMove",state.command_move+1,4)||
       !get(movement,"CPlayer_MovementServices","m_flCmdUpMove",state.command_move+2,4)||
       !get(movement,"CPlayer_MovementServices","m_vecLastMovementImpulses",state.last_movement_impulses,12)||
       !get(host.controller,"CBasePlayerController","m_nTickBase",&state.tick,4))return false;
    // Current SDK CNetworkVelocityVector: 16-byte prefix and 8-byte components.
    const auto net=TrickCore::Field("C_BaseEntity","m_vecVelocity");
    for(unsigned i=0;i<3;++i)
        if(!net||!native::copy(static_cast<char *>(pawn)+net+0x10+8*i,state.networked_velocity+i,4)||!std::isfinite(state.origin[i])||
           !std::isfinite(state.velocity[i])||!std::isfinite(state.networked_velocity[i])||
           !std::isfinite(state.last_movement_impulses[i])||!std::isfinite(state.command_move[i]))return false;
    // trials save m_vecLadderNormal (the movement services whole) and m_ignoreLadderJumpTime (run_command_trial FIELDS)
    state.ladder_valid=get(movement,"CCSPlayer_MovementServices","m_vecLadderNormal",state.ladder_normal,12)&&
        get(pawn,"C_CSPlayerPawn","m_ignoreLadderJumpTime",&state.ladder_jump_time,4)&&std::isfinite(state.ladder_jump_time);
    for(float v:state.ladder_normal)state.ladder_valid=state.ladder_valid&&std::isfinite(v);
    return std::isfinite(state.stamina)&&std::isfinite(state.duck)&&std::isfinite(state.surface_friction)&&state.tick>=0&&state.tick<INT_MAX;
}
// run_command_trial FIELDS puts both back since 12-16; kept as the check that they are readable
struct MoveTypes
{
    std::uint8_t type{},actual{};bool ok{};
    void save(){ok=get(host.pawn,"C_BaseEntity","m_MoveType",&type,1)&&get(host.pawn,"C_BaseEntity","m_nActualMoveType",&actual,1);}
    bool restore()const
    {
        const auto a=TrickCore::Field("C_BaseEntity","m_MoveType"),b=TrickCore::Field("C_BaseEntity","m_nActualMoveType");
        return ok&&native::copy(&type,reinterpret_cast<char *>(host.pawn)+a,1)&&native::copy(&actual,reinterpret_cast<char *>(host.pawn)+b,1);
    }
};
bool restored_types=true;
// a walk-ladder trial as one run: ticks of host.cmd from the command start. after(i, state)
// sees tick i and returns true to stop; the command may be rewritten in it for tick i + 1. False: no run, an unreadable /
// ineligible tick, or the run ended early.
bool branch(int ticks,const std::function<bool(int,const prediction::State &)> &after,double &rollback_ms)
{
    if(!host.cmd||ticks<1||!RunCommandTrial::Ready()||RunCommandTrial::Running())return false;
    MoveTypes types;types.save();if(!types.ok)return false;
    bool failed=false,stopped=false;auto last=Clock::now();
    const int ran=RunCommandTrial::Run(host.controller,host.pawn,host.cmd,host.before,ticks,[&](int tick)->bool
    {
        prediction::State s;float water{};
        if(!read_state(s)||!get(host.pawn,"C_BaseEntity","m_flWaterLevel",&water,4)){failed=true;return true;}
        const bool eligible=(s.actual_move_type==2||s.actual_move_type==9)&&s.ladder_valid&&std::isfinite(water)&&water<.5f&&!(s.flags&0x40);
        if(!eligible){failed=true;return true;}
        stopped=after(tick-1,s);last=Clock::now();return stopped;
    });
    rollback_ms=elapsed(last);
    if(!types.restore())restored_types=false;
    return ran>0&&!failed&&(stopped||ran==ticks);
}
struct Driver
{
    CUserCmd &cmd;CommandGuard &guard;Budget &budget;
    std::uint64_t root_buttons{},last_buttons{};bool failed{};double rollback_ms{};
    bool admit(int count=1)const{return !failed&&budget.admit(count);}
    bool rewind(){last_buttons=root_buttons;if(failed)return false;if(!guard.restore()){failed=true;return false;}return true;}
    // step, its command half: write the action for tick `tick` of the branch
    bool prepare(const Action &action,const prediction::State &state,int tick)
    {
        if(!admit()||!guard.restore())return false;
        if(tick)
        {
            // Edge events are historical. Future forecast commands hold input.
            cmd.CSGOUserCmd.BaseUserCmd->SubtickMoves.nCurrentSize=0;
            cmd.ButtonState.ValueChanged=cmd.ButtonState.ValueScroll=0;
        }
        const auto command_tape=tape(action,state,last_buttons,view_yaw(cmd),view_pitch(cmd));
        if(!fireman::publish(cmd,command_tape))return false;
        last_buttons=command_tape.buttons[0]|(cmd.ButtonState.Value&~owned);return true;
    }
    // step, its native half: the prepared ticks in one trial
    template<class After>bool run(int ticks,After after)
    {
        auto last=Clock::now();
        const bool ok=branch(ticks,[&](int i,const prediction::State &s)
        {
            ++budget.steps;budget.cost=std::clamp(std::max(budget.cost*.8,elapsed(last)*1.2),.005,5.);
            const bool stop=after(i,s);last=Clock::now();return stop;
        },rollback_ms);
        if(!ok)failed=true;return ok;
    }
    bool step(const Action &action,const prediction::State &state,int tick,prediction::TrialStep &result)
    {
        if(!prepare(action,state,tick))return false;
        return run(1,[&](int,const prediction::State &s){result.before=state;result.after=s;return true;});
    }
};
bool context(void *pawn,void *movement,Vec &half,std::uint64_t &buttons)
{
    const auto collision=native::field<unsigned char>(pawn,"C_BaseEntity","m_nActualMoveType");
    const auto water=native::field<float>(pawn,"C_BaseEntity","m_flWaterLevel");
    const auto at=TrickCore::Field("C_BaseModelEntity","m_Collision");
    auto *shape=at?static_cast<char *>(pawn)+at:nullptr;
    const auto mins=native::field<Vec>(shape,"CCollisionProperty","m_vecMins"),maxs=native::field<Vec>(shape,"CCollisionProperty","m_vecMaxs");
    // CInButtonState: vtable, then buttonstate1 / 2 / 3
    const auto keys=native::field<std::array<std::uint64_t,4>>(movement,"CPlayer_MovementServices","m_nButtons");
    if(!collision||(*collision!=2&&*collision!=9)||!water||!std::isfinite(*water)||*water>=.5f||!mins||!maxs||!keys)return false;
    half={std::max(std::abs(mins->x),std::abs(maxs->x)),std::max(std::abs(mins->y),std::abs(maxs->y)),maxs->z-mins->z};
    buttons=(*keys)[1];return std::isfinite(half.x)&&std::isfinite(half.y)&&std::isfinite(half.z)&&half.x>0&&half.x<=64&&half.y>0&&half.y<=64&&half.z>0&&half.z<=128;
}
// the context and State at the start of the command's tick
// (RunCommandTrial::CommandStart replays the commands the game has not predicted yet)
const char *capture(Vec &half,std::uint64_t &buttons,prediction::State &root)
{
    if(!RunCommandTrial::Ready()||RunCommandTrial::Running()||
       !RunCommandTrial::Unpredicted(host.controller,host.pawn,host.cmd,host.before))return "Prediction unavailable";
    bool context_ok=false,state_ok=false;
    if(!RunCommandTrial::CommandStart(host.controller,host.pawn,host.cmd,[&]{context_ok=context(host.pawn,host.movement,half,buttons);state_ok=read_state(root);}))
        return "Prediction unavailable";
    if(!context_ok)return "Restored movement context unavailable";
    return state_ok?nullptr:"Prediction state unavailable";
}
struct Probe
{
    void *pawn,*movement;Budget &budget;bool valid=true;
    bool healthy()const{return valid;}
    bool admit(){if(sample.traces>=160||!budget.admit()){trace_row.search_reason=sample.traces>=160?"Trace limit reached":"Time reserve exhausted during discovery";valid=false;return false;}++sample.traces;return true;}
    bool ladder(Vec start,Vec end,Vec half,ProbeHit &out)
    {
        if(!admit())return false;ladder_trace::Hit h;
        if(!ladder_trace::trace(movement,pawn,start,end,half,h)){trace_row.search_reason="Checked ladder trace unavailable or faulted";valid=false;return false;}
        out={h.fraction,h.point,h.normal,h.start_solid,h.ladder};return true;
    }
    bool solid(Vec start,Vec end,Vec half,ProbeHit &out)
    {
        if(!admit())return false;native_trace::Hit h;
        const native_trace::Bounds bounds{{-half.x,-half.y,0},{half.x,half.y,half.z}};
        if(!native_trace::trace(movement,pawn,{start.x,start.y,start.z},{end.x,end.y,end.z},bounds,h)){trace_row.search_reason="Player-solid trace unavailable or faulted";valid=false;return false;}
        out={h.fraction,start+(end-start)*h.fraction,{h.normal.x,h.normal.y,h.normal.z},h.start_solid,false};return true;
    }
};
// slice-0 ray outcomes of the last fan (log 12-13: "no candidates" right beside a ladder found before, cause unknown)
struct FanMiss {unsigned solid{},blocked{},other{},open{};} fan_miss;
// measured ladder faces of this map: a fan that misses one (narrow face between rays, start solid) still gets it
std::vector<Target> known;std::string known_map;
std::vector<Target> &known_here()
{
    const std::string level=native::map_key();
    if(level!=known_map){known.clear();known_map=level;}
    return known;
}
void remember(const Target &t)
{
    if(!t.has_face||t.side||!t.bottom_known)return;
    auto &list=known_here();
    for(auto &k:list)if(same_face(k,t)){k=t;return;}
    if(list.size()>=16)list.erase(list.begin());
    list.push_back(t);
}
void recall(const prediction::State &root,Vec half,std::vector<Target> &targets)
{
    for(const auto &k:known_here())
        if(root.origin[2]+half.z>=k.bottom-.5f&&horizontal(target_origin(k,half)-position(root))<320&&
           std::none_of(targets.begin(),targets.end(),[&](const Target &t){return same_face(t,k);}))targets.push_back(k);
}
// the ladder the player is on as a measured Target (normal = m_vecLadderNormal, bottom / width / floor by probes)
bool ladder_target(const prediction::State &root,Vec half,Target &out)
{
    const Vec n{root.ladder_normal[0],root.ladder_normal[1],0};const float len=horizontal(n);
    if(len<.5f)return false;
    Target t;t.normal=n*(1/len);t.tangent={-t.normal.y,t.normal.x,0};t.plane_slope=root.ladder_normal[2]/len;
    const float support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
    t.point=position(root)-t.normal*support;if(t.plane_slope<0)t.point.z+=half.z;
    t.has_face=t.native_ladder=true;
    Budget budget;budget.prior=used;Probe probe{host.pawn,host.movement,budget};
    if(!measure_target(probe,t,root,half))return false;
    remember(t);out=t;return true;
}
bool collect_physics(void *pawn,void *movement,const prediction::State &root,Physics &out)
{
    auto *cvars=Interfaces::pConVar;if(!cvars)return false;
    static CConVar *air{},*gravity{},*cap{};
    if(!air)air=cvars->GetConVar("sv_airaccelerate");if(!gravity)gravity=cvars->GetConVar("sv_gravity");if(!cap)cap=cvars->GetConVar("sv_air_max_wishspeed");
    constexpr std::uint32_t EConVarType_Float32=7;
    if(!air||!gravity||!cap||air->nType!=EConVarType_Float32||gravity->nType!=EConVarType_Float32||cap->nType!=EConVarType_Float32)return false;
    auto speed=native::field<float>(movement,"CPlayer_MovementServices","m_flMaxspeed");
    auto scale=native::field<float>(pawn,"C_BaseEntity","m_flActualGravityScale");
    if(!speed||!scale)return false;
    out={air->value.fl*(*speed)*std::clamp(root.surface_friction,.01f,1.f),gravity->value.fl*(*scale),cap->value.fl};
    return std::isfinite(out.acceleration)&&out.acceleration>0&&out.acceleration<100000&&std::isfinite(out.gravity)&&out.gravity>0&&out.gravity<10000&&std::isfinite(out.air_cap)&&out.air_cap>0;
}
void fallback_targets(Probe &probe,const prediction::State &root,Vec half,std::vector<Target> &targets)
{
    // 12-05 (user "not fast enough to catch ladders"): feet-height rays alone found a ladder below only once level with
    // its bottom (9u left in the log); look-down slices: the same fan every 64u under the feet while the shaft
    // down to it is open, reach 320 (the geometry reach)
    constexpr float REACH=320,SLICE=64;constexpr int SLICES=5;
    const Vec feet=position(root);fan_miss={};
    for(int slice=0;slice<SLICES&&probe.healthy()&&targets.size()<8;++slice)
    {
    Vec start=feet;start.z-=SLICE*float(slice);
    if(slice)
    {
        ProbeHit shaft;if(!probe.solid(feet,start,half,shaft))break;
        if(shaft.start_solid||shaft.fraction<1)break;
    }
    // 12-13: 32 rays at the feet (16 left 117u gaps at 300u, a 32u face fits between)
    const int rays=slice?16:32;
    for(int i=0;i<rays&&probe.healthy();++i)
    {
        const float yaw=float(i)*6.283185307f/float(rays);
        const Vec direction{std::cos(yaw),std::sin(yaw),0};const Vec end=start+direction*REACH;ProbeHit hit;
        if(!probe.ladder(start,end,half,hit))continue;
        if(hit.start_solid||!hit.ladder||hit.fraction>=1||std::abs(hit.normal.z)>.1f)
        {if(!slice)++(hit.start_solid?fan_miss.solid:hit.fraction>=1?fan_miss.open:fan_miss.other);continue;}
        const Vec normal{hit.normal.x,hit.normal.y,0};const float len=horizontal(normal);if(len<.8f){if(!slice)++fan_miss.other;continue;}
        // Ladder contents can be traced through solid walls. Reject an earlier
        // player-solid blocker instead of steering to an occluded ladder.
        ProbeHit blocker;if(!probe.solid(start,end,half,blocker))break;
        if(blocker.start_solid||blocker.fraction+.01f<hit.fraction){if(!slice)++fan_miss.blocked;continue;}
        const Vec n=normal*(1/len);const float support=std::abs(n.x)*half.x+std::abs(n.y)*half.y;
        Target t;t.normal=n;t.tangent={-n.y,n.x,0};t.plane_slope=hit.normal.z/len;
        t.point=hit.point-n*support;
        // Trace origins are feet. A negative-Z outward normal contacts the top
        // of the asymmetric standing hull, not its feet; preserve that anchor.
        if(t.plane_slope<0)t.point.z+=half.z;
        t.has_face=t.native_ladder=true;
        if(std::none_of(targets.begin(),targets.end(),[&](const Target &other){return same_face(t,other);}))targets.push_back(t);
        if(targets.size()>=8)break;
    }
    }
}
bool same_left(const Target &target)
{
    if(!left_valid||now()>left_until)return false;
    if(target.handle&&left_target.handle)return target.handle==left_target.handle;
    return horizontal(target.point-left_target.point)<48&&dot(target.normal,left_target.normal)>.8f;
}
}
bool begin(const Options &o,bool key_active,bool side_key_active,unsigned who,unsigned next)
{
    const std::string current_map=native::map_key();
    if(actor!=who||map!=current_map||(previous_sequence&&next!=previous_sequence&&next!=previous_sequence+1))
    {
        clear_plan();engaged=jumped=pressed_on_ladder=previous_air=rush=false;left_valid=false;launch_until=ground_since=0;target_locked=false;geometry_reset();
        actor=who;map=current_map;was_active=false;previous_type=2;have_published=false;decision={};exit_state={};
    }
    if(sequence!=next){used=0;sample={};sequence=next;trace_row={};trace_row.actor=who;trace_row.sequence=next;trace_row.map=current_map;}
    active=o.enabled&&key_active;
    side_active=o.enabled&&o.sides_only&&side_key_active;
    if(have_configuration&&(configured.approach!=o.approach||configured.crouch_jump!=o.crouch_jump||previous_side!=side_active)){clear_plan();target_locked=false;decision={};}
    configured=o;have_configuration=true;previous_side=side_active;
    diagnostic::journal.begin(o.diagnostics,active,who,next,current_map);
    if(!active)have_published=false;
    if(!active){clear_plan();engaged=jumped=pressed_on_ladder=previous_air=rush=false;launch_until=0;was_active=false;target_locked=false;left_valid=false;decision={};exit_state={};}
    previous_sequence=next;
    return active;
}
bool run(CUserCmd *cmd,void *pawn,void *movement,CCSPlayerController *controller,unsigned next,const Options &o)
{
    const auto start=Clock::now();pending=false;
    trace_row={};trace_row.actor=actor;trace_row.sequence=next;trace_row.map=map;
    trace_row.side_active=side_active;
    pending_reapplication=false;trace_row.kind=diagnostic::Kind::Decision;
    if(!active||!cmd||!cmd->CSGOUserCmd.BaseUserCmd){publish_status("Idle",start);return false;}
    if(fault){clear_plan();publish_status("Input rollback failed; reload required",start);return false;}
    host.cmd=cmd;host.pawn=static_cast<C_CSPlayerPawn *>(pawn);host.movement=movement;host.controller=controller;
    Vec half;prediction::State root;
    if(const char *failure=capture(half,previous_buttons,root)){clear_plan();publish_status(failure,start);return false;}
    if(!finite(root)||!root.ladder_valid){clear_plan();publish_status("Checked ladder state unavailable",start);return false;}
    trace_row.state=root;trace_row.half=half;
    // later CreateMove passes of the same command keep the previous command's answer
    static unsigned air_sequence{};static bool was_air{};
    // log 12-09: head surf took the catch cmd (yield, no run) -> chain broke -> fast catch "ownership withheld"; one yielded cmd allowed
    if(air_sequence!=next){was_air=air_chain(previous_air,air_sequence,next);air_sequence=next;}
    previous_air=!ladder(root)&&!ground(root);
    if(engaged||target_locked){trace_row.target=engaged?engaged_target:locked_target;trace_row.target_valid=true;}
    trace_row.kind=diagnostic::Kind::Observe;diagnostic::journal.observe(trace_row);trace_row.kind=diagnostic::Kind::Decision;
    const auto &hint=engaged?engaged_target:locked_target;
    if(engaged||target_locked){trace_row.target=hint;trace_row.target_valid=true;trace_row.gap=horizontal(alignment_goal(root,hint,half,false,o.approach)-position(root));}
    if(!was_active)
    {
        pressed_on_ladder=ladder(root);was_active=true;exit_state={};
        Target t;
        if(pressed_on_ladder&&!engaged&&!side_active&&ladder_target(root,half,t)&&hands_adopt(root,t,true))
        {
            pressed_on_ladder=false;engaged=target_locked=true;engaged_target=locked_target=t;
            if(configured.diagnostics)MESSAGE_INFO("[fireman] hands off on a climbed ladder: slide %.0fu to %.0f",root.origin[2]-t.bottom,t.bottom);
        }
    }
    const bool rising=engaged&&exit_state.rising(root,next);exit_state.observe(root,next);
    // Reuse the selected action rather than searching9..11 times per command.
    // The final callback validates it from the current state, not an old render
    // position. No unbounded replay envelope or stale final proof is reused.
    if(rising&&ladder(root))
    {
        Action neutral;neutral.pitch=view_pitch(*cmd);neutral.yaw=view_yaw(*cmd);
        pending_action=neutral;pending_root=root;pending_expected=root;pending_encoding_root=root;pending_encoding_buttons=previous_buttons;pending_target=engaged_target;pending_end=End::launch;
        pending_reapplication=true;pending=true;pending_rush=false;
        trace_row.action=neutral;trace_row.target=engaged_target;trace_row.target_valid=true;trace_row.plan_end=End::launch;
        publish_status("Preserving rising ground transition; native check pending",start);return true;
    }
    if(!rising&&decision.compatible(root,next,half,decision_half))
    {
        Action action=decision.action;
        if(ladder(root)&&action.jump&&!exit_ready(root,decision.target,half)&&jump_ready(root))
            action=slide_action(root,decision.target);
        pending_action=action;pending_root=root;pending_encoding_root=decision.root;pending_encoding_buttons=decision.previous_buttons;pending_target=decision.target;pending_end=decision.end;
        pending_expected=decision.expected;pending_reapplication=true;pending=true;pending_rush=decision.rush;
        trace_row.action=action;trace_row.target=decision.target;trace_row.target_valid=true;trace_row.plan_end=decision.end;
        publish_status("Reapplying command decision; native check pending",start);return true;
    }
    if(ground(root))
    {
        if(!engaged)target_locked=rush=false;
        if(!ground_since)ground_since=now();
        if(!engaged||now()-ground_since>.25){pressed_on_ladder=false;left_valid=false;}
    }
    else ground_since=0;
    if(pressed_on_ladder){clear_plan();publish_status("Hold Fireman before approaching the ladder",start);previous_type=root.actual_move_type;return false;}
    if(ladder(root))
    {
        if(engaged&&side_active&&(!engaged_target.side||!face_matches(root,engaged_target)))
        {clear_plan();engaged=false;target_locked=false;decision={};publish_status("Active side mode refuses a front or changed native face; restart before catch",start);previous_type=9;return false;}
        const auto offset=next-plan_sequence;
        if(!engaged&&plan.end==End::catching&&offset>0&&offset<=unsigned(plan.count)&&matches(root,plan.states[offset])){engaged=true;engaged_target=plan.target;target_locked=true;locked_target=plan.target;}
        // An incompatible render callback may discard the long forecast, then
        // later callbacks republish the same final-validated catch. Recover
        // only its exact next-command endpoint, never an arbitrary attachment.
        if(!engaged&&target_locked&&have_published&&published_sequence+1==next&&
            decision.valid&&decision.sequence==published_sequence&&decision.end==End::catching&&
            ladder(decision.expected)&&root.tick==decision.expected.tick&&
            matches(root,decision.expected)&&face_matches(root,decision.target))
        {engaged=true;engaged_target=decision.target;locked_target=decision.target;}
        // ours_ladder (log 12-05: a published catch landed off its exact forecast, ownership was withheld and the
        // player hung on the ladder): caught out of our own active fall = ride it; the ride plan is trial-checked anyway
        if(!engaged&&fell_onto(root,was_air))
        {
            Target t;
            if(target_locked&&face_matches(root,locked_target))t=locked_target;
            else if(!side_active)ladder_target(root,half,t);
            if(t.bottom_known)
            {
                engaged=target_locked=true;engaged_target=locked_target=t;
                if(configured.diagnostics)MESSAGE_INFO("[fireman] fall catch adopted off the forecast: z %.1f vz %.1f bottom %.1f",root.origin[2],root.velocity[2],t.bottom);
            }
        }
        if(!engaged){clear_plan();publish_status(target_locked?"Attached state did not match the published catch; ownership withheld":"Manual ladder movement",start);previous_type=9;return false;}
        rush=false;
    }
    else if(previous_type==9&&engaged)
    {
        left_target=engaged_target;left_valid=true;left_until=now()+.5;launch_until=now()+3;
        jumped=root.velocity[2]>20;
    }
    previous_type=root.actual_move_type;
    if(engaged&&!ladder(root)&&!ground(root)&&root.velocity[2]>20)jumped=true;
    if(engaged&&!ladder(root)&&jumped)
    {
        clear_plan();if(ground(root)){engaged=false;launch_until=0;}
        publish_status("Launch observed; free movement",start);return false;
    }
    if(!ladder(root)&&ground(root)&&(!engaged||!launch_until)){clear_plan();publish_status("Waiting for an airborne approach",start);return false;}
    // 12-05: steer on the way up too (the 5 misses of the log were short hops that waited out their whole rise here);
    // the catch itself still waits for the fall's last 0.2 s (catch_window)
    if(launch_until&&now()>launch_until){engaged=false;launch_until=0;clear_plan();}
    const float pitch=view_pitch(*cmd),yaw=view_yaw(*cmd);
    if(!collect_physics(pawn,movement,root,physics)){clear_plan();publish_status("Movement physics unavailable",start);return false;}
    CommandGuard guard(*cmd);if(guard.backup.count<0){clear_plan();publish_status("Too many input subticks",start);return false;}
    Budget budget;budget.prior=used+elapsed(start);budget.cost=step_cost;budget.reserve=restore_cost;
    Plan chosen;bool accepted=false,keep=false;
    prediction::Report result;
    // the trial session = this callback; every branch inside is its own RunCommandTrial::Run
    Driver driver{*cmd,guard,budget,previous_buttons,previous_buttons};restored_types=true;
    const bool ok=[&]{
        const unsigned offset=next-plan_sequence;
        if(!rising&&plan.count&&offset<unsigned(plan.count)&&matches(root,plan.states[offset])&&
            (plan.end!=End::riding||plan.count-int(offset)>8)&&driver.admit())
        {
            prediction::TrialStep check;
            if(driver.rewind()&&driver.step(plan.actions[offset],root,0,check)&&matches(check.after,plan.states[offset+1]))
            {
                chosen=plan;for(int i=0;i<plan.count-int(offset);++i){chosen.actions[i]=plan.actions[i+offset];chosen.states[i]=plan.states[i+offset];}
                chosen.count=plan.count-int(offset);chosen.states[chosen.count]=plan.states[plan.count];accepted=keep=true;return true;
            }
            if(driver.failed)return false;
        }
        const int available=budget.affordable(40);
        const int horizon=std::clamp(available-8,2,32);
        if(!driver.admit(2))return true;
        if(rising)
        {accepted=rising_plan(driver,root,pitch,yaw,chosen);if(!accepted)trace_row.search_reason="Native neutral input could not preserve the rising ground transition";}
        else if(ladder(root))accepted=ride_plan(driver,root,pitch,yaw,o.crouch_jump,horizon,engaged_target,half,chosen);
        else if(engaged&&launch_until)accepted=floor_jump_plan(driver,root,pitch,yaw,o.crouch_jump,std::min(horizon,12),chosen);
        else
        {
            Probe probe{pawn,movement,budget};std::vector<Target> targets;
            if(target_locked&&root.origin[2]+half.z>=locked_target.bottom-.5f&&horizontal(target_origin(locked_target,half)-position(root))<320&&(!side_active||locked_target.side))targets.push_back(locked_target);
            else
            {
                target_locked=false;geometry_targets(position(root),320,side_active,targets);
                std::vector<Target> fronts;
                auto &discovery=side_active?fronts:targets;
                if(side_active)geometry_targets(position(root),320,false,fronts);
                catalog_targets();
                if(!side_active)fallback_targets(probe,root,half,discovery);
                if(side_active)
                {
                    std::stable_sort(fronts.begin(),fronts.end(),[&](const Target &a,const Target &b){return horizontal(a.point-position(root))<horizontal(b.point-position(root));});
                    SideSearch sides;
                    const auto scan_fronts=[&](const auto &hints){for(auto front:hints)
                    {
                        if(sides.fronts>=2||!probe.healthy()||!driver.admit(3))break;
                        if(!front.bottom_known&&!measure_target(probe,front,root,half))continue;
                        discover_sides(probe,front,root,half,targets,sides);
                    }};
                    scan_fronts(fronts);
                    if(targets.empty()&&probe.healthy()&&driver.admit(3))
                    {std::vector<Target> fallback;fallback_targets(probe,root,half,fallback);scan_fronts(fallback);}
                    trace_row.side_fronts=sides.fronts;trace_row.side_probes=sides.probes;trace_row.side_hits=sides.hits;
                    trace_row.side_wrong_normal=sides.wrong_normal;trace_row.side_blocked=sides.blocked;trace_row.side_candidates=sides.accepted;
                    if(probe.healthy())trace_row.search_reason=sides.accepted?"Native side/edge candidates discovered":sides.fronts?"No native perpendicular side/edge with hull clearance":"No validated front face for side discovery";
                }
                else
                {
                    const size_t found=targets.size();recall(root,half,targets);
                    static double fan_log{};
                    if(!found&&targets.size()&&configured.diagnostics&&now()-fan_log>1)
                    {
                        fan_log=now();
                        MESSAGE_INFO("[fireman] ray fan missed a known ladder %.0fu away (z %.1f, at the feet: %u start solid, %u blocked, %u not ladder, %u open, %u traces): recalled",
                            horizontal(target_origin(targets[0],half)-position(root)),root.origin[2],fan_miss.solid,fan_miss.blocked,fan_miss.other,fan_miss.open,sample.traces);
                    }
                }
                // Stable nearest-first ordering; no frame-dependent cursor.
                std::stable_sort(targets.begin(),targets.end(),[&](const Target &a,const Target &b){
                    return horizontal(alignment_goal(root,a,half,false,true)-position(root))<horizontal(alignment_goal(root,b,half,false,true)-position(root));});
            }
            trace_row.targets=unsigned(targets.size());
            if(targets.empty()&&trace_row.search_reason.empty())trace_row.search_reason="No nearby ladder candidates from parsed catalog, entity cache or native ray fan";
            for(auto target:targets)
            {
                if(!driver.admit(3)){trace_row.search_reason="Time reserve exhausted before candidate validation";break;}
                if(same_left(target)){trace_row.search_reason="Recent exit excludes this ladder for up to0.5s within the same bind attempt";++trace_row.skipped;continue;}
                if(side_active&&!target.side){++trace_row.skipped;continue;}
                trace_row.target=target;trace_row.target_valid=true;
                if(!target.bottom_known&&!measure_target(probe,target,root,half)){if(trace_row.search_reason.empty())trace_row.search_reason="Could not measure a finite ladder face, bottom and width";++trace_row.rejected;continue;}
                ++trace_row.measured;trace_row.target=target;remember(target);
                // 40 (rush range only) = the whole fall of a hop off the floor (a17: 28 cmds apex -> floor), so doomed is seen while
                // it can be fixed; tall ladders keep 24
                const bool can_rush=o.approach&&!target.side_path&&rush_drop(root,target,half,physics);const int reach=can_rush?40:24;
                Plan candidate;const char *catch_reason=nullptr;int depth=std::clamp(budget.affordable(reach),2,reach);bool doomed=false;
                bool early=false;
                const int early_depth=o.approach&&!rush?std::min(early_ticks(root,target,half,physics),depth/2):0;
                if(early_depth>=3)
                {
                    Plan fast;early=catch_plan(driver,root,target,half,0.f,early_depth,true,fast,physics,nullptr,nullptr,true)&&early_pays(fast,target,half,physics);
                    if(early)
                    {
                        candidate=fast;
                        if(configured.diagnostics)MESSAGE_INFO("[fireman] early grab: z %.1f vz %.1f, %.0fu to slide",root.origin[2],root.velocity[2],root.origin[2]-target.bottom);
                    }
                    if(driver.failed)return false;
                    depth=std::clamp(budget.affordable(reach),2,reach);
                }
                bool candidate_ok=early||catch_plan(driver,root,target,half,0.f,depth,o.approach,candidate,physics,&catch_reason,nullptr,rush&&can_rush,&doomed);
                if(!candidate_ok&&rush&&can_rush&&!driver.failed&&driver.admit(3))
                    candidate_ok=catch_plan(driver,root,target,half,0.f,std::clamp(budget.affordable(reach),2,reach),o.approach,candidate,physics,&catch_reason,nullptr,false,&doomed);
                else if(!rush&&doomed&&can_rush&&!driver.failed&&driver.admit(3))
                {
                    Plan fast;const char *fast_reason=nullptr;bool fast_doomed=false;
                    rush=catch_plan(driver,root,target,half,0.f,std::clamp(budget.affordable(reach),2,reach),o.approach,fast,physics,&fast_reason,nullptr,true,&fast_doomed);
                    if(configured.diagnostics)MESSAGE_INFO("[fireman] parked catch misses (%s) z %.1f vz %.1f: rush %s",catch_reason?catch_reason:"lands uncaught",
                        root.origin[2],root.velocity[2],rush?(fast.end==End::catching?"catches":"steers in"):fast_reason?fast_reason:"failed");
                    if(rush){candidate=fast;candidate_ok=true;doomed=fast_doomed;}
                }
                // doomed plan (parked or rush, budget left or not): search again next cmd, never kept
                if(candidate_ok&&doomed&&candidate.end!=End::catching){candidate.count=1;candidate.truncated=true;}
                if(candidate_ok)
                {
                    chosen=candidate;accepted=true;locked_target=target;target_locked=true;break;
                }
                if(driver.failed)return false;
                ++trace_row.rejected;trace_row.search_reason=catch_reason?catch_reason:"Native catch / approach policy rejected candidate";
            }
        }
        return !driver.failed;
    }();
    result.restored=restored_types;result.rollback_ms=driver.rollback_ms;
    result.message=!result.restored?"Move type restore failed":ok?"botox trials finished":"botox trial rejected or unavailable";
    trace_row.prediction_reason=result.message;
    const bool restored=guard.restore();fault=!restored;
    step_cost=budget.cost;restore_cost=std::clamp(result.rollback_ms*1.5+.03,.08,1.);
    sample.steps+=budget.steps;
    if(!ok||!result.restored||!restored){clear_plan();publish_status("Native trial or rollback unavailable",start);return false;}
    if(!accepted||!chosen.count){clear_plan();if(!engaged&&++failed_target>=8){target_locked=false;failed_target=0;}publish_status(side_active?"No confirmed side catch":"No confirmed ladder plan",start);return false;}
    failed_target=0;
    if(engaged)chosen.target=engaged_target;
    trace_row.gap=horizontal(alignment_goal(root,chosen.target,half,false,o.approach)-position(root));
    // Require the current prefix and actual state to agree before publication.
    trace_row.action=chosen.actions[0];trace_row.target=chosen.target;trace_row.target_valid=true;
    trace_row.truncated=chosen.truncated;trace_row.plan_end=chosen.end;
    plan=chosen;plan_sequence=next;pending_action=chosen.actions[0];pending_root=root;pending_expected=chosen.states[1];pending=true;pending_encoding_root=root;pending_encoding_buttons=previous_buttons;pending_rush=chosen.rush;
    pending_target=chosen.target;pending_end=chosen.end;
    // Defer publication until after aim/nospread. A rejected final command then
    // restores the real user input, not an already-written Fireman command.
    publish_status(keep?"Continuing native plan":chosen.end==End::catching?"Native catch predicted":chosen.end==End::approach?"Approaching ladder":chosen.end==End::launch?"Native launch predicted":"Native descent / release plan",start);
    return true;
}
// the published command's input, re-encoded on later CreateMove passes of the same command (the pawn is part way
// into the tick there, so no fresh native check is possible)
struct Published {bool valid{};unsigned command{};Action action;prediction::State root;std::uint64_t buttons{};};
Published republish;
bool finish(CUserCmd *cmd)
{
    if(!cmd)return false;
    if(!pending)
    {
        if(!republish.valid||republish.command!=cmd->CommandNumber)return false;
        CommandGuard guard(*cmd);if(guard.backup.count<0)return false;
        const auto command_tape=tape(republish.action,republish.root,republish.buttons,view_yaw(*cmd),view_pitch(*cmd));
        if(!fireman::publish(*cmd,command_tape))return false;
        guard.commit();return true;
    }
    republish.valid=false;
    const auto start=Clock::now();CommandGuard guard(*cmd);
    if(guard.backup.count<0){clear_plan();publish_status("Final input exceeds subtick capacity",start);return false;}
    const auto command_tape=tape(pending_action,pending_encoding_root,pending_encoding_buttons,view_yaw(*cmd),view_pitch(*cmd));
    if(!fireman::publish(*cmd,command_tape)){clear_plan();publish_status("Final command allocation/publication failed",start);return false;}
    bool same=false;prediction::Report check;Vec half;std::uint64_t buttons{};prediction::State pre;double rollback{};
    restored_types=true;host.cmd=cmd;
    const bool ok=!capture(half,buttons,pre)&&matches(pre,pending_root)&&
        branch(1,[&](int,const prediction::State &after){prediction::TrialStep s;s.before=pre;s.after=after;
            if(pending_target.side&&ladder(s.after)&&!face_matches(s.after,pending_target))return true;
            if(pending_reapplication){Decision candidate=decision;candidate.action=pending_action;candidate.end=pending_end;candidate.target=pending_target;candidate.rush=pending_rush;
                same=safe_reapplication(candidate,pending_root,s.after,trace_row.half);if(same)pending_expected=s.after;return true;}
            same=matches(s.after,pending_expected);return true;},rollback);
    check.restored=restored_types;check.message=ok?"botox final trial finished":"botox final trial unavailable or start changed";
    ++sample.steps;trace_row.prediction_reason=check.message;
    if(!ok||!same||!check.restored){clear_plan();publish_status("Final input changed; native plan rejected",start);return false;}
    guard.commit();pending=false;
    if(!pending_reapplication)
    {decision={true,sequence,pending_root,pending_expected,pending_action,pending_target,pending_end,pending_encoding_buttons,pending_rush};decision_half=trace_row.half;}
    have_published=true;published_sequence=sequence;
    trace_row.kind=diagnostic::Kind::Published;
    republish={true,cmd->CommandNumber,pending_action,pending_encoding_root,pending_encoding_buttons};
    publish_status("Final native command validated",start);
    return true;
}
void yield(const char *owner)
{
    clear_plan();if(owner)decision={};
    if(configured.diagnostics&&active){trace_row.kind=diagnostic::Kind::Yield;trace_row.reason=owner?owner:sample.reason;diagnostic::journal.record(trace_row);}
}
void reset()
{
    diagnostic::journal.end("Movement reset; attempt interrupted");have_published=false;decision={};exit_state={};republish={};
    clear_plan();active=side_active=pressed_on_ladder=was_active=engaged=jumped=rush=false;actor=sequence=previous_sequence=0;map.clear();launch_until=ground_since=0;left_valid=false;target_locked=false;geometry_reset();sample={};
}
}

namespace MovementInternal
{
	bool FiremanActive = false;

	// fr::begin every command, then fr::run in the ladder branch / its chain slot. owner = what
	// took the command first or the bind that has priority (fr::yield("... owns command" / "... has priority"))
	void Fireman(CUserCmd* pCommand, bool held, bool sideHeld, const char* owner)
	{
		namespace fr = movement::fireman;
		FiremanActive = false;

		C_CSPlayerPawn* pPawn = Globals::LocalPlayerPawn;
		CCSPlayerController* pController = Globals::LocalPlayerController;
		const uintptr_t services = pPawn ? TrickCore::Read<uintptr_t>(reinterpret_cast<uintptr_t>(pPawn), TrickCore::Field("C_BasePlayerPawn", "m_pMovementServices"), 0) : 0;
		if (!pCommand || !pCommand->CSGOUserCmd.BaseUserCmd || !pPawn || !pController || !pPawn->IsEntityAlive() || !services)
		{
			fr::reset();
			return;
		}

		fr::Options o;
		o.enabled = FiremanVars::Enabled;
		o.sides_only = FiremanVars::SidesOnly;
		o.approach = FiremanVars::Approach;
		o.diagnostics = FiremanVars::Diagnostics;

		const uintptr_t pawn = reinterpret_cast<uintptr_t>(pPawn);
		const unsigned actor = static_cast<unsigned>(pawn ^ (pawn >> 32));
		const bool active = fr::begin(o, held, sideHeld, actor, pCommand->CommandNumber);
		if (owner)
		{
			fr::yield(owner);
			return;
		}

		if (active && fr::run(pCommand, pPawn, reinterpret_cast<void*>(services), pController, pCommand->CommandNumber, o))
		{
			FiremanActive = true;
			return;
		}

		fr::yield();
	}

	// RunLast (fr::finish after aim): pass 1 publishes + validates the planned command with one more trial, later passes
	// of the same command write that input again
	bool WriteFireman(CUserCmd* pCommand)
	{
		if (!FiremanActive || !pCommand || !movement::fireman::finish(pCommand))
			return false;

		MoveRebuiltCommand = pCommand->CommandNumber;
		return true;
	}

	void ResetFireman()
	{
		movement::fireman::reset();
		FiremanActive = false;
	}
}
