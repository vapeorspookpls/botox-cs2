#pragma once
#include "geometry.h"
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
// prediction types the Fireman uses, in a fireman-only namespace (movement::prediction::State is the texturebug's, without the ladder fields).
namespace movement::fireman::prediction
{
struct State
{
    float origin[3]{}, velocity[3]{}, networked_velocity[3]{};
    float last_movement_impulses[3]{}, surface_friction{};
    std::uint32_t flags{}, ground{};
    float stamina{}, duck{};
    int tick{};
    std::uint8_t move_type{},actual_move_type{};
    float ladder_normal[3]{},ladder_jump_time{};
    // Checked-build field availability and finite values; not a catch proof.
    bool ladder_valid{};
    // Keep persisted command axes separate from the native impulse vector.
    // Directional opening writers historically consume the command axes.
    float command_move[3]{};
};
struct Report
{
    std::string message = "Not tested";
    bool restored{};
    double rollback_ms{};
};
struct TrialStep { State before{}, after{}; };
}
namespace movement::fireman
{
inline Vec operator+(Vec a,Vec b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec operator-(Vec a,Vec b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
inline Vec operator*(Vec a,float k){return {a.x*k,a.y*k,a.z*k};}
inline float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline float horizontal(Vec v){return std::hypot(v.x,v.y);}
inline Vec position(const prediction::State &s){return {s.origin[0],s.origin[1],s.origin[2]};}
inline Vec velocity(const prediction::State &s){return {s.velocity[0],s.velocity[1],s.velocity[2]};}
inline bool ladder(const prediction::State &s){return s.actual_move_type==9&&s.ladder_valid;}
inline bool ground(const prediction::State &s){return (s.flags&1)!=0;}
inline bool finite(const prediction::State &s)
{
    if((s.actual_move_type!=2&&s.actual_move_type!=9)||(s.flags&0x40))return false;
    for(float f:{s.origin[0],s.origin[1],s.origin[2],s.velocity[0],s.velocity[1],s.velocity[2],s.ladder_jump_time})if(!std::isfinite(f))return false;
    return s.actual_move_type!=9||s.ladder_valid;
}
inline bool matches(const prediction::State &a,const prediction::State &b)
{return horizontal(position(a)-position(b))<=.35f&&std::abs(a.origin[2]-b.origin[2])<=.35f&&horizontal(velocity(a)-velocity(b))<=2&&std::abs(a.velocity[2]-b.velocity[2])<=2&&a.move_type==b.move_type&&a.actual_move_type==b.actual_move_type&&(a.flags&3)==(b.flags&3)&&std::abs(a.duck-b.duck)<.03f&&std::abs(a.ladder_jump_time-b.ladder_jump_time)<.001f;}
struct Physics
{
    float acceleration=3750,gravity=800,air_cap=30;
};
struct Action
{
    int forward{},left{},jump{}; // jump 0=release, 1=hold, 2=fresh press
    bool duck{};
    float yaw{},pitch{},when{},duty=1;
};
enum class End {none,approach,catching,riding,launch};
struct Plan
{
    static constexpr int capacity=40;
    std::array<Action,capacity> actions{};
    std::array<prediction::State,capacity+1> states{};
    Target target{};int count{};bool truncated{},rush{};End end=End::none;float score=-std::numeric_limits<float>::infinity();
};
inline bool face_matches(const prediction::State &s,const Target &target)
{
    if(!target.has_face)return !target.side;
    const Vec n{s.ladder_normal[0],s.ladder_normal[1],0};const float len=horizontal(n);
    return len>.1f&&dot(n,target.normal)/len>.8f;
}
inline Vec face_point_at(const Target &t,float z)
{
    Vec p=t.point-t.normal*(t.plane_slope*(z-t.point.z));p.z=z;return p;
}
inline Vec hull_face_at(const Target &t,const prediction::State &s,Vec half)
{return face_point_at(t,s.origin[2]+(t.plane_slope<0?half.z:0));}
inline Vec target_origin(const Target &t,Vec half,float clearance=3.f)
{
    if(!t.has_face)return t.point;
    return t.point+t.normal*(std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y+clearance);
}
inline bool side_staged(const prediction::State &s,const Target &t,Vec half)
{
    if(!t.side_path)return false;
    const Vec delta=position(s)-t.front_point;
    const float support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
    // Only stage when the hull is still across the corner. A2u band switched
    // back to the outside waypoint during the final diagonal catch and could
    // oscillate forever. A quarter-unit corner guard avoids that loop.
    return dot(delta,t.normal)<support+.25f&&dot(delta,t.front_normal)>t.side_front_offset+.25f;
}
inline bool side_line_clear(const prediction::State &s,const Target &t,Vec half,Vec goal)
{
    const float side_support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
    const float front_support=std::abs(t.front_normal.x)*half.x+std::abs(t.front_normal.y)*half.y;
    const Vec a=position(s)-t.front_point,b=goal-t.front_point;
    const float s0=dot(a,t.normal),s1=dot(b,t.normal),u0=dot(a,t.front_normal),u1=dot(b,t.front_normal);
    if(u0-u1<=1e-6f)return s0-side_support>=.75f;
    const float at=std::clamp((u0-front_support)/(u0-u1),0.f,1.f);
    // Hull corner/line test: clear the side before crossing the front.
    return s0+(s1-s0)*at-side_support>=.75f;
}
inline bool side_route_staged(const prediction::State &s,const Target &t,Vec half,bool grab)
{
    if(!side_staged(s,t,half))return false;
    const float support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
    const Vec direct=t.front_point+t.normal*(support+(grab?-.35f:3.f))+t.front_normal*t.side_front_offset;
    return !side_line_clear(s,t,half,direct);
}
struct FaceContact {float gap{},lateral{},room{};bool overlap{};};
inline FaceContact face_contact(const prediction::State &s,const Target &t,Vec half)
{
    const Vec delta=position(s)-hull_face_at(t,s,half);
    const float normal_support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
    const float tangent_support=std::abs(t.tangent.x)*half.x+std::abs(t.tangent.y)*half.y;
    FaceContact c;c.gap=dot(delta,t.normal)-normal_support;c.lateral=dot(delta,t.tangent);
    c.room=t.half_width+tangent_support-std::abs(c.lateral);
    c.overlap=t.has_face&&c.room>(t.side_path?.025f:.1f);return c;
}
inline bool catch_alignment_safe(const prediction::State &s,const Target &t,Vec half)
{
    const auto c=face_contact(s,t,half);
    return t.side_path?c.overlap:std::abs(dot(velocity(s),t.tangent))*.2f<=std::max(0.f,c.room-1);
}
inline Vec alignment_goal(const prediction::State &s,const Target &t,Vec half,bool grab,bool approach)
{
    Vec goal=target_origin(t,half,grab?-.35f:3.f);
    if(t.has_face&&t.plane_slope!=0)goal=goal+hull_face_at(t,s,half)-t.point;
    if(t.side_path)
    {
        const float side_support=std::abs(t.normal.x)*half.x+std::abs(t.normal.y)*half.y;
        const float front_support=std::abs(t.front_normal.x)*half.x+std::abs(t.front_normal.y)*half.y;
        const bool staged=side_route_staged(s,t,half,grab);
        // First clear the finite front edge; then close along its narrow side.
        // Keep outside native acquisition until the normal catch window.
        return t.front_point+t.normal*(side_support+(grab&&!staged?-.35f:3.f))+
            t.front_normal*(staged?std::max(front_support+3.f,dot(position(s)-t.front_point,t.front_normal)):t.side_front_offset);
    }
    if(t.has_face)
    {
        const float lateral=dot(position(s)-t.point,t.tangent);
        // Park at the nearest safe part of the face, not its arbitrary center.
        // Manual catches preserve their lateral column while braking its drift.
        const float inner=std::max(0.f,t.half_width-2.f);
        goal=goal+t.tangent*(approach?std::clamp(lateral,-inner,inner):lateral);
    }
    return goal;
}
// Stopping-distance/arrival controller proposes a velocity change.
// CSGO air physics is NOT the acceptance oracle: CS2 trials validate all output.
inline float brake_travel(float speed,float decel,float dt)
{
    float distance=speed*dt;
    for(int i=0;i<128&&speed>0;++i){speed=std::max(0.f,speed-decel*dt*.9f);distance+=speed*dt;}
    return distance;
}
inline float closing_speed(float distance,const Physics &physics)
{
    constexpr float dt=1.f/64;
    float lo=0,hi=450;
    for(int i=0;i<12;++i){float mid=(lo+hi)*.5f;(brake_travel(mid,physics.acceleration,dt)<=distance?lo:hi)=mid;}
    return std::min(lo,distance/(4*dt));
}
inline bool floor_exit(const Target &t,Vec half)
{
    // A face can end well above its supporting floor while the player's hull
    // still overlaps the ladder. That end alone is not a floor-jump position.
    // Geometry only selects a proposal: native prediction must prove contact.
    return t.has_face&&t.bottom_known&&t.floor_known&&std::isfinite(half.z)&&half.z>0&&
        std::isfinite(t.floor_z)&&std::isfinite(t.face_bottom)&&t.floor_z+half.z>t.face_bottom+.1f;
}
inline float catch_height(const Target &t,Vec half)
{return floor_exit(t,half)?t.floor_z:t.bottom;}
inline float fastfall_time(const prediction::State &s,const Target &t,Vec half)
{
    const float height=std::max(0.f,s.origin[2]-catch_height(t,half)),speed=-s.velocity[2];
    // Native held jump preserves fall velocity during ladder cooldown: applying
    // airborne gravity here underestimates time and opens the catch too early.
    return speed>1?height/speed:std::numeric_limits<float>::infinity();
}
inline float fastfall_left(const prediction::State &s)
{return s.ladder_jump_time-float(s.tick+1)/64;}
inline constexpr float catch_margin=1.f/64;
inline bool catch_window(const prediction::State &s,const Target &t,Vec half)
{
    // Reserve one command for the observed root..root+1 callback baselines.
    // The native forecast below must still establish actual support contact.
    return t.bottom_known&&fastfall_time(s,t,half)<=.2f-catch_margin;
}
inline bool fastfall_catch(const prediction::State &s,const Target &t,Vec half,float entry_speed,float reserve=catch_margin)
{return ground(s)||(s.velocity[2]<=entry_speed+2&&fastfall_time(s,t,half)<=fastfall_left(s)-reserve);}
// far gate: steer only toward a face the air strafe can close before the catch window; beside the column (64u) never refuses
inline float time_to_height(float z,float vz,float h,float g)
{const float drop=z-h;return drop>0&&g>0?(vz+std::sqrt(vz*vz+2*g*drop))/g:0.f;}
inline bool reachable(const prediction::State &s,const Target &t,Vec half,const Physics &physics)
{
    const float gap=horizontal(alignment_goal(s,t,half,false,true)-position(s));
    if(gap<=64)return true;
    // 12-13 (log a18..a29 floor hops refused): arrival may fall inside the catch window, 2 ticks kept for the grab
    const float window=time_to_height(s.origin[2],s.velocity[2],catch_height(t,half),physics.gravity)-2.f/64;
    if(!(window>0))return false;
    // approach_action strafes (wish across the velocity): v^2 grows air_cap^2/2 a tick, a straight push stalls at air_cap
    float v2=std::max(horizontal(velocity(s)),physics.air_cap);v2*=v2;float reach=8;
    for(int k=0,ticks=std::min(int(window*64),640);k<ticks&&reach<gap;++k){reach+=std::sqrt(v2)/64;v2+=physics.air_cap*physics.air_cap*.5f;}
    return reach>=gap;
}
// ours_ladder: a ladder caught out of our own active airborne command is ours, forecast endpoint or not
inline bool fell_onto(const prediction::State &s,bool was_air){return was_air&&ladder(s)&&!ground(s);}
// was_air for cmd `next`: airborne at the last run cmd `last`, at most one cmd between taken by another trick (yield, no run)
inline bool air_chain(bool previous_air,unsigned last,unsigned next){return previous_air&&next-last<=2;}
// hands adopt: hanging on a climbed ladder, no keys, hold / toggle bind (always-on would slide every ladder pause),
// not at its foot
inline bool hands_adopt(const prediction::State &s,const Target &t,bool real_bind)
{return real_bind&&ladder(s)&&!ground(s)&&t.bottom_known&&s.origin[2]-t.bottom>16;}
inline bool jump_ready(const prediction::State &s)
{return float(s.tick+1)*(1.f/64)+.00001f>=s.ladder_jump_time;}
inline float into_yaw(const Target &t){return std::atan2(-t.normal.y,-t.normal.x)*57.295779513f;}
// LadderMove (client 0x8dbd70): 200 a key along the view, the part off the wall turned into down, all * sv_ladder_scale_speed.
// W at pitch 89 = 156 down, D pointing off the wall = 156 more; 89 not 90 deg off the normal cancels W's sideways creep.
// ponytail: 0.78 fixed, read sv_ladder_scale_speed if a server changes it
inline constexpr float slide_speed=2*200*.78f;
inline Action slide_action(const prediction::State &s,const Target &t)
{
    Action a;a.forward=1;a.pitch=89;a.yaw=into_yaw(t);
    // within 1u of the floor the off-wall key also pushes 200 off the ladder: last tick(s) with W alone
    if(t.bottom_known&&s.origin[2]-t.bottom<=slide_speed/64+1)return a;
    Vec n{s.ladder_normal[0],s.ladder_normal[1],0};if(horizontal(n)<.1f)n=t.normal;
    if(horizontal(n)<.1f)return a;
    a.left=-1;a.yaw=std::remainder(std::atan2(n.y,n.x)*57.295779513f+89,360.f);return a;
}
// rush: grab goal + strafe boost from afar (no 3u park), used only once the parked catch is forecast to miss
inline Action approach_action(const prediction::State &s,const Target &t,Vec half,float camera_pitch,const Physics &physics={},bool grab=false,bool approach=true,bool rush=false)
{
    // Native WALK acquisition sweeps2u along analog wish. Stay outside that
    // distance until the catch window; a1.5u stand-off still acquires early.
    Vec goal=alignment_goal(s,t,half,grab,approach);const Vec p=position(s);
    if(t.side&&t.has_face&&!t.side_path)
    {
        const float support=std::abs(t.tangent.x)*half.x+std::abs(t.tangent.y)*half.y;
        const float along=dot(p-goal,t.tangent);
        if(std::abs(along)>t.half_width+support+2)goal=goal+t.tangent*std::copysign(t.half_width+support+6,along);
    }
    Vec error=goal-p;error.z=0;const float distance=horizontal(error);
    const Vec vel{s.velocity[0],s.velocity[1],0};
    Vec wish=distance>.001f?error*(closing_speed(distance,physics)/distance)-vel:vel*-1;
    if(t.has_face)
    {
        const float normal_error=dot(error,t.normal),lateral_error=dot(error,t.tangent);
        const float normal_speed=std::copysign(closing_speed(std::abs(normal_error),physics),normal_error);
        const float lateral_speed=std::copysign(closing_speed(std::abs(lateral_error),physics),lateral_error);
        wish=t.normal*(normal_speed-dot(vel,t.normal))+t.tangent*(lateral_speed-dot(vel,t.tangent));
    }
    // Straight air input stops gaining when its projection reaches the native
    // wishspeed cap. The wish direction turns while there is braking room.
    // Enumerate legal yaw proposals, keeping the same measured target.
    const float speed=horizontal(vel),toward=closing_speed(distance,physics);
    // 12-13 (log a13/a34): no distance / speed floor; a straight push stalls at the air cap (21u in 45 ticks on a floor hop)
    if((!grab||rush)&&toward>speed+1&&
        distance>brake_travel(speed,physics.acceleration,1.f/64)+8)
    {
        const Vec n=error*(1/distance),tangent{-n.y,n.x,0};
        float best=-std::numeric_limits<float>::infinity();
        for(int degrees=0;degrees<=85;degrees+=5)for(float sign:{-1.f,1.f})
        {
            const float angle=degrees*.01745329252f;const Vec dir=n*std::cos(angle)+tangent*(sign*std::sin(angle));
            const float add=std::clamp(physics.air_cap-dot(vel,dir),0.f,physics.acceleration/64);
            const Vec next=vel+dir*add;const float score=dot(next,n)-std::abs(dot(next,tangent))*.01f;
            if(score>best){best=score;wish=dir*std::max(1.f,physics.acceleration/64);}
        }
    }
    // While catching, continue to close the final contact gap.
    if(grab&&horizontal(wish)<1)wish=t.normal*-1;
    Action a;a.pitch=camera_pitch;a.yaw=horizontal(wish)>.01f?std::atan2(wish.y,wish.x)*57.295779513f:into_yaw(t);
    if(horizontal(wish)>.05f){a.forward=1;a.duty=std::clamp(horizontal(wish)/(std::max(1.f,physics.acceleration)/64),.0625f,1.f);}
    a.jump=grab?1:0;return a;
}
template<class Driver,class Policy,class Stop>
bool rollout(Driver &d,const prediction::State &root,int ticks,Policy policy,Stop stop,Plan &out)
{
    out={};out.states[0]=root;
    if(!d.rewind())return false;
    // a branch is one native trial run (RunCommandTrial::Run from the command start, rewind = a new run).
    // Command i is written before tick i runs and read after it; admit / policy / step / stop keep this order.
    const int count=std::clamp(ticks,1,Plan::capacity);bool failed=false;
    const auto prepare=[&](int i)
    {
        // An exhausted forecast budget does not invalidate already simulated
        // commands. The caller still applies its catch/descent/exit predicates.
        // A native failure below remains a rejection of the entire branch.
        if(!d.admit()){out.truncated=true;return false;}
        const auto action=policy(out.states[i],i);
        if(!d.prepare(action,out.states[i],i)){failed=true;return false;}
        out.actions[i]=action;return true;
    };
    if(!prepare(0))return false;
    if(!d.run(count,[&](int i,const prediction::State &after)
    {
        if(!finite(after)){failed=true;return true;}
        out.states[i+1]=after;out.count=i+1;
        if(stop(out,i)||i+1>=count)return true;
        return !prepare(i+1);
    }))failed=true;
    return !failed&&out.count>0;
}
// rush only for a short drop left (hop at a ladder foot): a tall ladder keeps waiting for the fast-slide window
inline bool rush_drop(const prediction::State &s,const Target &t,Vec half,const Physics &p)
{return time_to_height(s.origin[2],s.velocity[2],catch_height(t,half),p.gravity)<=.5f;}
// early grab: a short fall never gets to slide_speed for long enough (243u from rest), the ladder beats the air there.
// Only falling, beside the face. taken = ticks until the catch, z = height at it
inline bool slide_beats_fall(const prediction::State &s,const Target &t,Vec half,const Physics &p,float taken,float z)
{
    const float h=catch_height(t,half);
    return s.velocity[2]<=0&&z>h&&taken/64+(z-h)/slide_speed+3.f/64<time_to_height(s.origin[2],s.velocity[2],h,p.gravity);
}
inline int early_ticks(const prediction::State &s,const Target &t,Vec half,const Physics &p)
{
    const auto c=face_contact(s,t,half);
    if(!t.bottom_known||t.side_path||!c.overlap||c.gap<-.5f||c.gap>16)return 0;
    const float close=std::max(0.f,c.gap-2)/std::max(-dot(velocity(s),t.normal),p.air_cap);
    const float z=s.origin[2]+s.velocity[2]*close-p.gravity*close*close*.5f;
    return slide_beats_fall(s,t,half,p,close*64,z)?int(close*64)+6:0;
}
// the rush catch really is quicker down than the fall
inline bool early_pays(const Plan &v,const Target &t,Vec half,const Physics &p)
{return v.end==End::catching&&slide_beats_fall(v.states[0],t,half,p,float(v.count),v.states[v.count].origin[2]);}
// rush (log 12-09 10:53 a13/a14/a17: parked catch arrived late or attached outside the fast-slide window -> fell to the
// floor): push into the face now, jump held from 6u, any attach that holds or lands = caught (ride_plan slides it down).
// doomed: this forecast reached the floor uncaught or attached outside the window (not a face mismatch)
template<class Driver>bool catch_plan(Driver &d,const prediction::State &root,const Target &target,Vec half,float pitch,int ticks,bool approach,Plan &out,const Physics &physics={},const char **failure=nullptr,const Action *opening=nullptr,bool rush=false,bool *doomed=nullptr)
{
    if(failure)*failure=nullptr;if(doomed)*doomed=false;
    const auto fail=[&](const char *reason){if(failure)*failure=reason;return false;};
    const auto contact=face_contact(root,target,half);
    if(!target.bottom_known||root.origin[2]+half.z<target.bottom-.5f||
        (!approach&&(!contact.overlap||contact.gap<-.5f||contact.gap>2.f||!catch_window(root,target,half))))return fail("Outside validated catch contact / timing window");
    if(approach&&!reachable(root,target,half,physics))return fail("Ladder out of reach before the catch window");
    const bool support=floor_exit(target,half);
    int first=-1;bool caught=false,rejected=false,mismatch=false;float entry_speed{};Plan p;const char *rejection="Catch forecast rejected";
    if(!rollout(d,root,ticks,[&](const auto &s,int index){if(ladder(s)){if(rush&&s.velocity[2]>-slide_speed)return slide_action(s,target);Action a;a.jump=1;a.pitch=pitch;a.yaw=into_yaw(target);return a;}
        if(rush){auto a=approach_action(s,target,half,pitch,physics,true,approach,true);if(face_contact(s,target,half).gap>6)a.jump=0;return a;}
        if(index==0&&opening&&!catch_window(s,target,half))return *opening;
        // Preserve enough lateral overlap for the native cooldown, rather than
        // accepting a fast sideways pass after only two attached states.
        // Side/edge columns can expose less than1u of real overlap. Their full
        // native continuation already proves retention; the normal-face1u
        // heuristic otherwise prevents these candidates from ever catching.
        const bool straight=catch_alignment_safe(s,target,half);
        return approach_action(s,target,half,pitch,physics,catch_window(s,target,half)&&straight&&(!target.side_path||!side_route_staged(s,target,half,true)),approach);},[&](const Plan &v,int i){
        const auto &s=v.states[i+1];
        if(ladder(s))
        {
            if(!face_matches(s,target)){rejection="Native catch face mismatch";rejected=mismatch=true;return true;}
            if(rush){if(first<0)first=i;caught=ground(s)||i>first;return caught;}
            if(first<0&&!catch_window(v.states[i],target,half)){rejection="Native attachment before safe catch window";rejected=true;return true;}
            if(first<0){first=i;entry_speed=v.states[i].velocity[2];}
            if(support)
            {
                if(ground(s)){caught=true;return true;}
                // Two attached states alone do not prove a fast slide to the
                // floor. Reject native slowdown or an insufficient deadline,
                // and continue the bounded forecast until support is observed.
                if(!fastfall_catch(s,target,half,entry_speed))
                {rejection=s.velocity[2]>entry_speed+2?"Native catch slowed before support":"Native fastfall deadline insufficient for support";rejected=true;return true;}
            }
            else if(i>first){caught=s.origin[2]<v.states[first].origin[2]-.1f||ground(s);return true;}
        }
        else if(first>=0){caught=(support||rush)&&ground(s);rejected=!caught;rejection="Native forecast left ladder before support";return true;}
        return ground(s)||s.actual_move_type!=2&&s.actual_move_type!=9;
    },p))return fail(p.truncated?"Catch forecast budget exhausted before a usable step":"Native catch forecast or rewind failed");
    if(doomed)*doomed=!caught&&!mismatch&&(rejected||ground(p.states[p.count]));
    if(rejected)return fail(rejection);
    p.target=target;p.rush=rush;
    if(caught){p.end=End::catching;p.score=10000.f+float(first);out=p;return true;}
    const bool unconfirmed_input=support&&std::any_of(p.actions.begin(),p.actions.begin()+p.count,[](const auto &a){return a.jump!=0;});
    if(first>=0||unconfirmed_input)
    {
        // A short forecast can keep an already validated WALK staging prefix,
        // but never publish catch input whose floor continuation is unproved.
        int safe=0;while(safe<p.count&&!p.actions[safe].jump&&!ladder(p.states[safe+1]))++safe;
        if(!approach||!safe)return fail("Catch forecast ended before native support confirmation");p.count=safe;p.truncated=true;
    }
    if(!approach||(!target.handle&&!target.native_ladder))return fail("No validated catch / approach hint");
    const Vec goal=alignment_goal(root,target,half,false,true);const float before=horizontal(goal-position(root)),after=horizontal(goal-position(p.states[p.count]));
    const float speed=horizontal(velocity(root)),last_speed=horizontal(velocity(p.states[p.count]));
    const bool closing=after<before-.05f;
    const bool braking=before<8&&after<before+.25f&&last_speed<speed-.2f;
    const bool parked=before<1&&after<1&&last_speed<1&&!ground(p.states[p.count]);
    if(!closing&&!braking&&!parked)return fail("Native staging did not improve approach");
    p.end=End::approach;p.score=before-after-last_speed*.002f;out=p;return true;
}
inline bool launched(const prediction::State &before,const prediction::State &after,Vec normal)
{
    // A horizontal ladder detach may retain ground. It is an intermediate
    // state, not proof of an upward jump; the ride policy releases/represses.
    return after.actual_move_type==2&&
        (after.velocity[2]>20.f||dot(velocity(after),normal)>std::max(25.f,dot(velocity(before),normal)+10));
}
inline bool near_bottom(const prediction::State &s,const Target &t)
{return t.bottom_known&&s.origin[2]-t.bottom<=std::max(3.f,std::max(0.f,-s.velocity[2])/64+1);}
inline bool exit_ready(const prediction::State &s,const Target &t,Vec half)
{return ground(s)||(!floor_exit(t,half)&&near_bottom(s,t));}
inline bool ground_jump(const prediction::State &before,const prediction::State &after,const Action &action)
{return action.jump&&ground(before)&&!ground(after)&&after.velocity[2]>20&&after.origin[2]>before.origin[2]+.1f;}

template<class Driver>bool rising_plan(Driver &d,const prediction::State &root,float pitch,float yaw,Plan &out)
{
    // A rising ground-jump can still report LADDER for a command. Never issue
    // another fresh detach merely to force its type to WALK. Accept neutral
    // only when native simulation proves continued upward airborne movement.
    Plan p;if(!rollout(d,root,1,[&](const auto &,int){Action a;a.pitch=pitch;a.yaw=yaw;return a;},[](const Plan &,int){return true;},p))return false;
    const auto &s=p.states[1];
    if(ground(s)||s.velocity[2]<=20||s.velocity[2]<root.velocity[2]-25||s.origin[2]<=root.origin[2])return false;
    p.end=End::launch;p.score=20000+s.velocity[2];out=p;return true;
}
template<class Driver>bool ride_plan(Driver &d,const prediction::State &root,float pitch,float yaw,bool crouch,int ticks,const Target &target,Vec half,Plan &out)
{
    if(!target.bottom_known)return false;
    const Vec normal{root.ladder_normal[0],root.ladder_normal[1],0};
    // mode 0 / 1 = hold / release jump in the ladder cooldown, press at jump_ready; 2 = fresh press on every exit-ready tick.
    // -1 rejected, 0 riding, 1 launched. away: back key (flat pitch) on the press tick
    bool sticky=false;
    const auto attempt=[&](int mode,bool ducked,bool away,Plan &p)
    {
        bool detached=false,success=false,invalid=false,released=false,stuck=false;int walk_ticks=0;
        const auto policy=[&](const prediction::State &s,int i){Action a;a.yaw=into_yaw(target);a.pitch=pitch;
            if(ladder(s))
            {
                const bool press=mode==2||jump_ready(s);
                if(exit_ready(s,target,half)){a.jump=press?2:mode==1?0:1;a.duck=ducked&&press;if(away&&press){a.forward=-1;a.pitch=0;}return a;}
                if(near_bottom(s,target)&&!jump_ready(s)&&s.velocity[2]>=-200)
                {a.jump=mode==1?0:1;return a;}
                // Preserve freefall inside the native cooldown only while it beats the slide keys.
                if(!jump_ready(s)&&s.velocity[2]<(near_bottom(s,target)?-200:-slide_speed)){a.jump=1;return a;}
                return slide_action(s,target);
            }
            if(ground(s))
            {
                if(!released){released=true;return a;}
                a.jump=2;a.duck=ducked;
            }
            else if(i&&p.actions[i-1].jump==0)released=true;
            return a;
        };
        if(!rollout(d,root,ticks,policy,[&](const Plan &v,int i){
            const auto &before=v.states[i],&after=v.states[i+1];
            if(target.side&&ladder(after)&&!face_matches(after,target)){invalid=true;return true;}
            // log 12-09 19:18 cmd 31080: jump on the ladder foot stayed LADDER rising 298 -> fell back, hopped again
            if(ground_jump(before,after,v.actions[i])){if(ladder(after))sticky=stuck=true;else success=true;return true;}
            if(ladder(before)&&!ladder(after))
            {
                const bool floor_transition=target.floor_known&&ground(after);
                if((!exit_ready(before,target,half)&&!floor_transition)||(!launched(before,after,normal)&&!floor_transition)){invalid=true;return true;}
                detached=true;released=false;
            }
            if(detached&&!ladder(after))
            {
                ++walk_ticks;
                success=!ground(after)&&after.velocity[2]>20;
                // No nearby supporting floor: the native outward detach itself
                // is the available ladder exit, without invented upward speed.
                if(!target.floor_known&&walk_ticks>=2&&!ground(after)&&dot(velocity(after),normal)>25)success=true;
            }
            if(detached&&ladder(after)){invalid=true;return true;}
            return success;
        },p)||invalid)return -1;
        // the slide before a stuck press is still a ride; the press itself is never published
        if(stuck&&--p.count<1)return -1;
        p.target=target;const auto &last=p.states[p.count];
        if(success){p.end=End::launch;p.score=10000+last.origin[2]+std::max(0.f,last.velocity[2])*.15f;return 1;}
        const bool descent=last.origin[2]<root.origin[2]-.05f;
        const bool waiting=ladder(last)&&near_bottom(last,target)&&!jump_ready(root);
        if(!descent&&!waiting&&!detached)return -1;
        p.end=End::riding;p.score=root.origin[2]-last.origin[2];return 0;
    };
    for(bool away:{false,true})
    {
        if(away&&!sticky)break;
        for(int mode=0;mode<2;++mode)for(bool ducked:{true,false})
        {
            if(ducked&&!crouch)continue;
            Plan p;const int result=attempt(mode,ducked,away,p);
            if(result>0)
            {
                // log 12-09 10:53 a15: landed inside the ladder cooldown, held jump 6 ticks standing until jump_ready
                bool waited=false;for(int j=0;j<p.count;++j)waited=waited||(exit_ready(p.states[j],target,half)&&!jump_ready(p.states[j]));
                Plan eager;if(waited&&d.admit(2)&&attempt(2,ducked,away,eager)>0&&eager.count<p.count)p=eager;
                out=p;return true;
            }
            if(result==0&&p.score>out.score)out=p;
            if(!d.admit(2))return out.count>0;
        }
    }
    return out.count>0;
}
template<class Driver>bool floor_jump_plan(Driver &d,const prediction::State &root,float pitch,float yaw,bool crouch,int ticks,Plan &out)
{
    for(bool ducked:{false,true})
    {
        if(ducked&&!crouch)continue;bool released=false,pressed=false,success=false;Plan p;
        if(!rollout(d,root,ticks,[&](const auto &s,int){Action a;a.pitch=pitch;a.yaw=yaw;a.duck=ducked;
            if(!released){released=true;return a;}if(ground(s)){a.jump=2;pressed=true;}return a;},[&](const Plan &v,int i){const auto &s=v.states[i+1];success=pressed&&!ground(s)&&s.velocity[2]>20;return success||ladder(s);},p)||!success)continue;
        const auto &last=p.states[p.count];p.end=End::launch;p.score=last.origin[2]+last.velocity[2]*.15f;
        if(p.score>out.score)out=p;
    }
    return out.count>0;
}
}
