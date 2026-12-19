// decided on the first pass over a cmd (PlanStrafe), written on every pass last (EmitStrafe)
#include "../shared/feature_api.h"
#include "../../../config/variables.h"
#include "../../practice/practice.h"
#include "advanced_strafe.h"

namespace
{
	constexpr int AIR_STEPS = 32;        // air strafer steps
	constexpr int QUANTIZED_STEPS = 16;  // quantized strafer steps
	constexpr float MIN_STRAFE_SPEED = 5.f;

	enum class Kind { None, Brake, Air, Quantized };

	struct VelocityPlan
	{
		Kind Type = Kind::None;
		int Count = 0;
		float Forward[AIR_STEPS] = {};
		float Left[AIR_STEPS] = {};
		float YawDelta[QUANTIZED_STEPS] = {};
		float ImpulseForward = 0.f;
		float ImpulseLeft = 0.f;
	};

	VelocityPlan Strafe;

	// air strafer state
	uint64_t AirLastButtons = 0, AirLastPressed = 0;
	bool SideSwitch = false;

	// quantized strafer state
	uint64_t QuantizedLastButtons = 0, QuantizedLastPressed = 0;
	int SubstepCounter = 0;

	void CheckButton(uint64_t currentButtons, uint64_t button, uint64_t& lastButtons, uint64_t& lastPressed)
	{
		if (currentButtons & button && (!(lastButtons & button) || (button & IN_MOVELEFT && !(lastPressed & IN_MOVERIGHT)) || (button & IN_MOVERIGHT && !(lastPressed & IN_MOVELEFT)) || (button & IN_FORWARD && !(lastPressed & IN_BACK)) || (button & IN_BACK && !(lastPressed & IN_FORWARD))))
		{
			if (button & IN_MOVELEFT)
				lastPressed &= ~static_cast<uint64_t>(IN_MOVERIGHT);
			else if (button & IN_MOVERIGHT)
				lastPressed &= ~static_cast<uint64_t>(IN_MOVELEFT);
			else if (button & IN_FORWARD)
				lastPressed &= ~static_cast<uint64_t>(IN_BACK);
			else if (button & IN_BACK)
				lastPressed &= ~static_cast<uint64_t>(IN_FORWARD);

			lastPressed |= button;
		}
		else if (!(currentButtons & button))
		{
			lastPressed &= ~button;
		}
	}

	void TrackButtons(uint64_t currentButtons, uint64_t& lastButtons, uint64_t& lastPressed)
	{
		CheckButton(currentButtons, IN_MOVELEFT, lastButtons, lastPressed);
		CheckButton(currentButtons, IN_MOVERIGHT, lastButtons, lastPressed);
		CheckButton(currentButtons, IN_FORWARD, lastButtons, lastPressed);
		CheckButton(currentButtons, IN_BACK, lastButtons, lastPressed);
		lastButtons = currentButtons;
	}

	float CommandYaw(CUserCmd* pCommand, const PreState& pre)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		return pBase->ViewAngles ? pBase->ViewAngles->Angle.y : pre.BaseYaw;
	}

	// ---- quantized strafer ----

	float RefIdealAngle(float speed, float dt, float wishspeed, float airAccel, float airMaxWishspeed)
	{
		if (speed < 1.f)
			return 15.f;

		const float accelSpeed = wishspeed * airAccel * dt;
		float cosTheta;

		if (accelSpeed >= airMaxWishspeed)
			cosTheta = airMaxWishspeed / (2.f * speed);
		else
			cosTheta = (airMaxWishspeed - accelSpeed) / speed;

		cosTheta = std::clamp(cosTheta, -1.f, 1.f);
		return std::fmaxf(std::acosf(cosTheta) * RAD_TO_DEG, 1.f);
	}

	float RefAirStrafer(float velX, float velY, float targetYaw, float dt, bool sideSwitch, float wishspeed, float airAccel, float airMaxWishspeed)
	{
		const float speed = std::sqrtf(velX * velX + velY * velY);
		const float theta = RefIdealAngle(speed, dt, wishspeed, airAccel, airMaxWishspeed);

		if (speed < 15.f)
			return targetYaw;

		const float velAngle = std::atan2f(velY, velX) * RAD_TO_DEG;
		const float velDelta = NormalizeYaw(targetYaw - velAngle);

		if (std::fabsf(velDelta) > 2.f)
			return NormalizeYaw(velDelta > 0.f ? velAngle + theta : velAngle - theta);

		return NormalizeYaw(sideSwitch ? velAngle + theta : velAngle - theta);
	}

	void RefAirAccelSim(float& velX, float& velY, float wishdirYaw, float frameTime, float friction, float wishspeed, float airAccel, float airMaxWishspeed)
	{
		const float yawRad = wishdirYaw * DEG_TO_RAD;
		const float wishDirX = std::cosf(yawRad);
		const float wishDirY = std::sinf(yawRad);

		const float capped = std::fminf(wishspeed, airMaxWishspeed);
		const float dot = velX * wishDirX + velY * wishDirY;
		const float addSpeed = capped - dot;

		if (addSpeed <= 0.f)
			return;

		const float accelSpeed = wishspeed * airAccel * friction * frameTime;
		const float step = std::fminf(accelSpeed, addSpeed);

		velX += wishDirX * step;
		velY += wishDirY * step;
	}

	// quantized strafer: true = handled this tick (the airstrafe stays out)
	bool PlanQuantized(CUserCmd* pCommand, const PreState& pre)
	{
		if (pre.OnGround)
			return false;

		const uint64_t currentButtons = pCommand->ButtonState.Value;
		if (currentButtons & IN_SPRINT)
			return false;

		TrackButtons(currentButtons, QuantizedLastButtons, QuantizedLastPressed);

		const Vector3D velocity = pre.Velocity;
		const float speed2D = Speed2D(velocity);
		// Angle the server moves us relative to (the anti-aim angle when AA is on).
		const float commandYaw = CommandYaw(pCommand, pre);
		// Where the player is actually looking.
		const float cameraYaw = pre.ViewAngles.y;

		float playerForward = 0.f, playerLeft = 0.f;
		if (QuantizedLastPressed & IN_FORWARD)
			playerForward = 1.f;
		else if (QuantizedLastPressed & IN_BACK)
			playerForward = -1.f;
		if (QuantizedLastPressed & IN_MOVELEFT)
			playerLeft = -1.f;
		else if (QuantizedLastPressed & IN_MOVERIGHT)
			playerLeft = 1.f;

		if (playerForward == 0.f && playerLeft == 0.f)
			return false;

		if (speed2D < MIN_STRAFE_SPEED)
			return false;

		const float airAccelerate = ConVarFloat("sv_airaccelerate", 12.f);
		const float airMaxWishspeed = ConVarFloat("sv_air_max_wishspeed", 30.f);
		const float surfaceFriction = pre.SurfaceFriction;

		// Real max speed for the held weapon (250 knife, ~215 rifles...).
		const float maxSpeed = pre.MaxSpeed;

		// Direction the keys ask for, in CAMERA space (left positive).
		const float keyOffset = std::atan2f(-playerLeft, playerForward) * RAD_TO_DEG;
		const float targetYaw = NormalizeYaw(cameraYaw + keyOffset);

		// The impulse the server will actually apply, relative to command_yaw.
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		float impulseForward = pBase->ForwardMove;
		float impulseLeft = pBase->SideMove;
		if (std::fabsf(impulseForward) < 0.01f && std::fabsf(impulseLeft) < 0.01f)
		{
			impulseForward = playerForward;
			impulseLeft = -playerLeft;
		}
		const float baseYawOffset = std::atan2f(impulseLeft, impulseForward) * RAD_TO_DEG;

		const float subFrame = TICK_INTERVAL / static_cast<float>(QUANTIZED_STEPS);

		float accYaw = commandYaw;
		float simX = velocity.x;
		float simY = velocity.y;
		int injected = 0;

		for (int i = 1; i <= QUANTIZED_STEPS; ++i)
		{
			const bool entrySide = ((SubstepCounter + i) % 2) == 0;
			const float wishdirYaw = RefAirStrafer(simX, simY, targetYaw, subFrame, entrySide, maxSpeed, airAccelerate, airMaxWishspeed);

			const float targetViewYaw = NormalizeYaw(wishdirYaw - baseYawOffset);
			const float yawDelta = NormalizeYaw(targetViewYaw - accYaw);

			if (std::fabsf(yawDelta) <= 0.01f)
				break;

			Strafe.YawDelta[injected++] = yawDelta;
			accYaw = targetViewYaw;
			RefAirAccelSim(simX, simY, wishdirYaw, subFrame, surfaceFriction, maxSpeed, airAccelerate, airMaxWishspeed);
		}

		if (injected <= 0)
			return false;

		Strafe.Type = Kind::Quantized;
		Strafe.Count = injected;
		Strafe.ImpulseForward = impulseForward;
		Strafe.ImpulseLeft = impulseLeft;
		++SubstepCounter;

		static ULONGLONG lastLog = 0;
		if (LogEvery(lastLog, 1000))
			MESSAGE_INFO("[strafe] quantized strafe: cmd %u, %d yaw steps (first %.2f), impulse %.2f/%.2f, speed %.1f, target yaw %.1f",
				pCommand->CommandNumber, injected, Strafe.YawDelta[0], impulseForward, impulseLeft, speed2D, targetYaw);
		return true;
	}

	// air strafer
	void PlanAir(CUserCmd* pCommand, const PreState& pre, bool airOn, bool quantizedHandled)
	{
		CBaseUserCmdPB* pBase = pCommand->CSGOUserCmd.BaseUserCmd;
		const uint64_t currentButtons = pCommand->ButtonState.Value;
		const bool shiftHeld = (currentButtons & IN_SPRINT) != 0;
		const bool inAir = !pre.OnGround;

		if (shiftHeld && inAir)
		{
			if (!airOn)
				return;

			const Vector3D& vel = pre.Velocity;
			float forwardMove = 0.f;
			float leftMove = 0.f;

			if (Speed2D(vel) > 10.f)
			{
				const float velYaw = std::atan2f(vel.y, vel.x) * RAD_TO_DEG;
				const float viewYaw = CommandYaw(pCommand, pre);
				const float relativeYaw = (velYaw - viewYaw) * DEG_TO_RAD;

				forwardMove = std::clamp(-std::cosf(relativeYaw), -1.f, 1.f);
				leftMove = std::clamp(-std::sinf(relativeYaw), -1.f, 1.f); // negated
			}

			Strafe.Type = Kind::Brake;
			Strafe.Count = 1;
			Strafe.Forward[0] = forwardMove;
			Strafe.Left[0] = leftMove;
			return;
		}

		// Track button state early (before any early exits) using pre-anti-aim buttons.
		TrackButtons(pre.Buttons, AirLastButtons, AirLastPressed);

		if (!airOn)
			return;

		if (quantizedHandled)
		{
			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 3000))
				MESSAGE_INFO("[strafe] airstrafe skipped: the quantized strafer handled this tick");
			return;
		}

		if (!inAir)
			return;

		const float airAccelerate = ConVarFloat("sv_airaccelerate", 12.f);
		const float airMaxWishspeed = ConVarFloat("sv_air_max_wishspeed", 30.f);

		const Vector3D viewAngles = pre.ViewAngles;
		const float backupForward = pBase->ForwardMove;
		const float backupLeft = pBase->SideMove;
		const float effectiveMaxspeed = pre.MaxSpeed;

		constexpr float frameTime = TICK_INTERVAL / static_cast<float>(AIR_STEPS);

		// Desired direction. Buttons first (last-pressed wins on opposite keys),
		// falling back to the game's own analog movement captured before
		// anti-aim, so keys still register if the button bits are missing.
		float keyForward = 0.f, keyLeft = 0.f;
		const char* keySource = "none";

		if (AirLastPressed & IN_FORWARD) keyForward += 1.f;
		if (AirLastPressed & IN_BACK) keyForward -= 1.f;
		if (AirLastPressed & IN_MOVELEFT) keyLeft += 1.f;
		if (AirLastPressed & IN_MOVERIGHT) keyLeft -= 1.f;
		if (keyForward != 0.f || keyLeft != 0.f)
			keySource = "buttons";

		if (keyForward == 0.f && keyLeft == 0.f && (std::fabsf(pre.BaseForward) > 0.1f || std::fabsf(pre.BaseLeft) > 0.1f))
		{
			keyForward = pre.BaseForward;
			keyLeft = pre.BaseLeft;
			keySource = "analog";
		}

		// physical WASD, only while CS2 has focus and nothing is typed in the menu
		if (keyForward == 0.f && keyLeft == 0.f && !n_practice::binds_blocked())
		{
			const auto down = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
			if (down('W')) keyForward += 1.f;
			if (down('S')) keyForward -= 1.f;
			if (down('A')) keyLeft += 1.f;
			if (down('D')) keyLeft -= 1.f;
			if (keyForward != 0.f || keyLeft != 0.f)
				keySource = "wasd";
		}
		const bool hasDirectionInput = std::fabsf(keyForward) > 0.1f || std::fabsf(keyLeft) > 0.1f;

		Vector3D velocity = pre.Velocity;
		const float surfaceFriction = pre.SurfaceFriction;

		{
			static ULONGLONG lastLog = 0;
			if (LogEvery(lastLog, 1000))
				MESSAGE_INFO("[strafe] airstrafe buttons=0x%llX pressed=0x%llX analog=(%.2f,%.2f) -> src=%s dir=(%.1f,%.1f) speed %.1f friction %.2f maxspeed %.1f",
					static_cast<unsigned long long>(pre.Buttons), static_cast<unsigned long long>(AirLastPressed), pre.BaseForward, pre.BaseLeft, keySource, keyForward, keyLeft,
					Speed2D(velocity), surfaceFriction, effectiveMaxspeed);
		}

		// Where we want to end up going (world yaw):
		//  - keys held: camera yaw + key direction (A = left, S = back, W+D = 45 right, ...)
		//  - no keys, fully directional: hold the current heading
		//  - no keys otherwise: classic autostrafe toward where you look
		float desiredYaw = viewAngles.y;
		if (hasDirectionInput)
			desiredYaw += std::atan2f(keyLeft, keyForward) * RAD_TO_DEG;
		else if (GET_VARIABLE(g_variables.m_mv_air_strafe_directional, bool) && Speed2D(velocity) > 10.f)
			desiredYaw = std::atan2f(velocity.y, velocity.x) * RAD_TO_DEG;
		desiredYaw = NormalizeYaw(desiredYaw);

		// The engine interprets forward/left relative to the cmd's viewangles.
		const float cmdYaw = CommandYaw(pCommand, pre);
		const float airCap = airMaxWishspeed;
		const float accelStep = airAccelerate * effectiveMaxspeed * frameTime * surfaceFriction * 0.5f;

		for (int i = 0; i < AIR_STEPS; ++i)
		{
			const float speed = std::sqrtf(velocity.x * velocity.x + velocity.y * velocity.y);
			float fm = backupForward, lm = backupLeft;

			if (speed < 30.f)
			{
				// Too slow for air-strafing to matter: push straight at the target.
				if (hasDirectionInput)
				{
					const float rel = (desiredYaw - cmdYaw) * DEG_TO_RAD;
					fm = std::cosf(rel);
					lm = std::sinf(rel);
				}
			}
			else
			{
				// Optimal wish angle to velocity: speed after the step is maximised
				// when v*cos(phi) = cap - accel. phi <= 90, so every step GAINS speed
				// while turning toward the chosen side.
				const float cosPhi = std::clamp((airCap - accelStep) / speed, -1.f, 1.f);
				const float phi = std::acosf(cosPhi);
				const float stepTurn = std::atan2f(accelStep * std::sinf(phi), speed + accelStep * cosPhi) * RAD_TO_DEG;

				const float velYaw = std::atan2f(velocity.y, velocity.x) * RAD_TO_DEG;
				const float delta = NormalizeYaw(desiredYaw - velYaw);

				float side;
				if (std::fabsf(delta) <= stepTurn * 1.5f)
				{
					// On course: alternate sides so we gain speed without drifting.
					side = SideSwitch ? 1.f : -1.f;
					SideSwitch = !SideSwitch;
				}
				else
				{
					side = delta > 0.f ? 1.f : -1.f; // positive yaw = turn left
				}

				const float wishYaw = velYaw + side * phi * RAD_TO_DEG;
				const float rel = (wishYaw - cmdYaw) * DEG_TO_RAD;
				fm = std::cosf(rel);
				lm = std::sinf(rel); // leftmove + = left
			}

			fm = std::clamp(fm, -1.f, 1.f);
			lm = std::clamp(lm, -1.f, 1.f);

			// Advance the simulated velocity with the same air-accel model,
			// so the next subtick steers from where we'll actually be.
			{
				Vector3D f, l;
				AngleVectors2D(cmdYaw, f, l); // l is the LEFT vector
				float wx = f.x * fm + l.x * lm;
				float wy = f.y * fm + l.y * lm;
				const float wlen = std::sqrtf(wx * wx + wy * wy);
				if (wlen > 0.0001f)
				{
					wx /= wlen;
					wy /= wlen;
					const float wishSpeed = std::fminf(wlen * effectiveMaxspeed, effectiveMaxspeed);
					const float capped = std::fminf(wishSpeed, airCap);
					const float add = capped - (velocity.x * wx + velocity.y * wy);
					if (add > 0.f)
					{
						const float gain = std::fminf(accelStep, add);
						velocity.x += wx * gain;
						velocity.y += wy * gain;
					}
				}
			}

			Strafe.Forward[i] = fm;
			Strafe.Left[i] = lm;
		}

		Strafe.Type = Kind::Air;
		Strafe.Count = AIR_STEPS;
	}

	CSubtickMoveStep* AddTurnStep(CUserCmd* pCommand, float when, float forward, float left, float yawDelta)
	{
		CSubtickMoveStep* pStep = AddStep(pCommand, 0, false, when, forward, left, false, true, false);
		if (pStep)
		{
			pStep->SetBits(MOVESTEP_BITS_ANALOG_PITCH_DELTA | MOVESTEP_BITS_ANALOG_YAW_DELTA);
			pStep->AnalogYawDelta = yawDelta;
			pStep->AnalogPitchDelta = 0.f;
		}
		return pStep;
	}
}

namespace MovementInternal
{
	StrafePlan Plan;

	void PlanStrafe(CUserCmd* pCommand, const PreState& pre)
	{
		Plan.Valid = false;
		Strafe.Type = Kind::None;
		Strafe.Count = 0;

		// ladder glide / no regrab took the keys out of this cmd: a strafe wish would catch the ladder
		if (GlideCommand == pCommand->CommandNumber || NoRegrabCommand == pCommand->CommandNumber || LadderTopCommand == pCommand->CommandNumber)
			return;

		// every strafe type: the hop press was timed on this cmd without strafe steps, with them it comes too late after the landing
		if (JumpBugActive || BhopPressCommand == pCommand->CommandNumber || BlockBotCommand == pCommand->CommandNumber)
			return;

		if (AirStuckVars::Type == 1)
		{
			AdvancedStrafe::Plan(pCommand);
			return;
		}
		AdvancedStrafe::Reset();

		const bool airOn = GET_VARIABLE(g_variables.m_mv_air_strafe, bool) && BindActive(g_variables.m_mv_air_strafe_key);

		bool quantizedHandled = false;
		if (airOn && GET_VARIABLE(g_variables.m_mv_strafe_quantized, bool))
			quantizedHandled = PlanQuantized(pCommand, pre);

		PlanAir(pCommand, pre, airOn, quantizedHandled);

		if (Strafe.Type != Kind::None)
		{
			Plan.Valid = true;
			Plan.Command = pCommand->CommandNumber;
		}
	}

	void EmitStrafe(CUserCmd* pCommand)
	{
		if (AirStuckVars::Type == 1)
		{
			AdvancedStrafe::Emit(pCommand);
			return;
		}

		if (!Plan.Valid || Plan.Command != pCommand->CommandNumber || Strafe.Type == Kind::None || !Strafe.Count)
			return;

		// the strafe runs on a cmd without the game's steps: its forward / left (and an earlier pass's) go
		RemoveMovementSteps(pCommand, MOVE_KEYS, true);
		if (Strafe.Type == Kind::Quantized)
			RemoveAngleOnlySteps(pCommand);

		float lastForward = 0.f, lastLeft = 0.f;
		TickStartMove(pCommand, lastForward, lastLeft);

		if (Strafe.Type == Kind::Quantized)
		{
			float startWhen = 0.f;
			auto& subtickMoves = pCommand->CSGOUserCmd.BaseUserCmd->SubtickMoves;
			const int count = SubtickStepCount(pCommand);
			for (int i = 0; i < count; ++i)
			{
				if (CSubtickMoveStep* pStep = subtickMoves.pRep->tElements[i])
					startWhen = std::fmaxf(startWhen, pStep->When);
			}

			// Pin that impulse at the start of the tick so what we simulate is what
			// the server uses (it otherwise keeps last tick's impulse).
			AddTurnStep(pCommand, startWhen, Strafe.ImpulseForward - lastForward, Strafe.ImpulseLeft - lastLeft, 0.f);
			SetBaseMove(pCommand, Strafe.ImpulseForward, Strafe.ImpulseLeft);

			if (startWhen < 0.99f)
			{
				const float whenStep = (1.f - startWhen) / static_cast<float>(QUANTIZED_STEPS + 1);
				for (int i = 1; i <= Strafe.Count; ++i)
					AddTurnStep(pCommand, startWhen + static_cast<float>(i) * whenStep, 0.f, 0.f, Strafe.YawDelta[i - 1]);
			}
		}
		else
		{
			for (int i = 0; i < Strafe.Count; ++i)
			{
				const float when = Strafe.Type == Kind::Brake ? 0.f : static_cast<float>(i) / static_cast<float>(AIR_STEPS);
				AddStep(pCommand, 0, false, when, Strafe.Forward[i] - lastForward, Strafe.Left[i] - lastLeft, false, true, false);
				lastForward = Strafe.Forward[i];
				lastLeft = Strafe.Left[i];
			}

			SetBaseMove(pCommand, lastForward, lastLeft);
		}

		SortSubtickSteps(pCommand);
		MoveRebuiltCommand = pCommand->CommandNumber;
	}
}
