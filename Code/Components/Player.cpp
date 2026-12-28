// Copyright 2017-2020 Crytek GmbH / Crytek Group. All rights reserved.
#include "StdAfx.h"
#include "Player.h"

#include <CrySchematyc/Env/Elements/EnvComponent.h>
#include <CryCore/StaticInstanceList.h>
#include <CrySchematyc/Env/IEnvRegistrar.h>

#include <algorithm>

namespace
{
	static void RegisterPlayerComponent(Schematyc::IEnvRegistrar& registrar)
	{
		Schematyc::CEnvRegistrationScope scope = registrar.Scope(IEntity::GetEntityScopeGUID());
		{
			Schematyc::CEnvRegistrationScope componentScope = scope.Register(SCHEMATYC_MAKE_ENV_COMPONENT(CPlayerComponent));
		}
	}

	CRY_STATIC_AUTO_REGISTER_FUNCTION(&RegisterPlayerComponent);

	// Longest step simulated in one frame, so that a hitch does not launch the player
	constexpr float kMaxFrameTime = 0.05f;

	// The physics needs a few steps to leave the ground: ignore ground contact meanwhile
	constexpr float kTakeoffTime = 0.1f;

	// The measured velocity is averaged by the physics and lags behind ours.
	// Only a large gap that lasts means that an obstacle is blocking the player.
	constexpr float kBlockedSpeedGap = 3.f;
	constexpr float kBlockedTime = 0.12f;

	// A dash pressed slightly too early is remembered
	constexpr float kDashBufferTime = 0.12f;

	// Nearly weightless air dash. Not zero, because the physics needs a gravity direction.
	constexpr float kDashGravity = 0.1f;

	constexpr float kCameraDropSpeed = 6.f;

	Vec2 MoveTowards(const Vec2& current, const Vec2& target, float maxStep)
	{
		const Vec2 delta = target - current;
		const float distance = delta.GetLength();
		return distance <= maxStep ? target : current + delta * (maxStep / distance);
	}
}

void CPlayerComponent::Initialize()
{
	m_pCameraComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CCameraComponent>();
	m_pInputComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CInputComponent>();
	m_pCharacterController = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CCharacterControllerComponent>();
	m_pAdvancedAnimationComponent = m_pEntity->GetOrCreateComponent<Cry::DefaultComponents::CAdvancedAnimationComponent>();
}

Cry::Entity::EventFlags CPlayerComponent::GetEventMask() const
{
	return Cry::Entity::EEvent::GameplayStarted | Cry::Entity::EEvent::Update | Cry::Entity::EEvent::Reset;
}

void CPlayerComponent::ProcessEvent(const SEntityEvent& event)
{
	switch (event.event) {
		case Cry::Entity::EEvent::GameplayStarted: {
			InitInputs();
		}
		break;

		case Cry::Entity::EEvent::Update:
		{
			Movement(event.fParam[0]);
			Camera(event.fParam[0]);
		}
		break;

		case Cry::Entity::EEvent::Reset: {
			Reset();
		}
		break;
	}
}

void CPlayerComponent::InitInputs()
{
	m_pInputComponent->RegisterAction("player", "moveforward", [this](int activationMode, float value) {m_inputForward = value; });
	m_pInputComponent->BindAction("player", "moveforward", eAID_KeyboardMouse, eKI_W);

	m_pInputComponent->RegisterAction("player", "moveback", [this](int activationMode, float value) {m_inputBack = value; });
	m_pInputComponent->BindAction("player", "moveback", eAID_KeyboardMouse, eKI_S);

	m_pInputComponent->RegisterAction("player", "moveright", [this](int activationMode, float value) {m_inputRight = value; });
	m_pInputComponent->BindAction("player", "moveright", eAID_KeyboardMouse, eKI_D);

	m_pInputComponent->RegisterAction("player", "moveleft", [this](int activationMode, float value) {m_inputLeft = value; });
	m_pInputComponent->BindAction("player", "moveleft", eAID_KeyboardMouse, eKI_A);

	m_pInputComponent->RegisterAction("player", "yaw", [this](int activationMode, float value) {m_mouseDeltaRotation.y = -value; });
	m_pInputComponent->BindAction("player", "yaw", eAID_KeyboardMouse, eKI_MouseY);

	m_pInputComponent->RegisterAction("player", "pitch", [this](int activationMode, float value) {m_mouseDeltaRotation.x = -value; });
	m_pInputComponent->BindAction("player", "pitch", eAID_KeyboardMouse, eKI_MouseX);

	m_pInputComponent->RegisterAction("player", "jump", [this](int activationMode, float value) {  if (activationMode == eAAM_OnPress) m_jumpBufferTimer = m_jumpBufferTime; });
	m_pInputComponent->BindAction("player", "jump", eAID_KeyboardMouse, eKI_Space);

	m_pInputComponent->RegisterAction("player", "slide", [this](int activationMode, float value)
	{
		if (activationMode == eAAM_OnPress)
			m_wantsSlide = true;
		else if (activationMode == eAAM_OnRelease)
			m_wantsSlide = false;
	});
	m_pInputComponent->BindAction("player", "slide", eAID_KeyboardMouse, eKI_LCtrl);

	m_pInputComponent->RegisterAction("player", "dash", [this](int activationMode, float value) { if (activationMode == eAAM_OnPress) m_dashBufferTimer = kDashBufferTime; });
	m_pInputComponent->BindAction("player", "dash", eAID_KeyboardMouse, eKI_LShift);
}

void CPlayerComponent::Movement(float frameTime)
{
	IPhysicalEntity* pPhysics = m_pEntity->GetPhysics();
	if (!pPhysics)
		return;

	frameTime = std::min(frameTime, kMaxFrameTime);
	m_coyoteTimer = std::max(m_coyoteTimer - frameTime, 0.f);
	m_takeoffTimer = std::max(m_takeoffTimer - frameTime, 0.f);
	m_slideBoostTimer = std::max(m_slideBoostTimer - frameTime, 0.f);
	m_dashCooldownTimer = std::max(m_dashCooldownTimer - frameTime, 0.f);

	pe_status_living status;
	const bool hasStatus = pPhysics->GetStatus(&status) != 0;
	const Vec3 actualVelocity = hasStatus ? status.vel : Vec3(0.f, 0.f, 0.f);

	const bool isGrounded = m_takeoffTimer <= 0.f && m_pCharacterController->IsOnGround();
	const Vec3 groundNormal = isGrounded && hasStatus ? status.groundSlope : Vec3(0.f, 0.f, 1.f);
	if (isGrounded)
	{
		m_coyoteTimer = m_coyoteTime;
		m_airJumpsLeft = m_maxAirJumps;
		m_airDashesLeft = m_maxAirDashes;
	}

	if (m_state == EMovementState::Dashing)
	{
		m_dashTimer -= frameTime;
		if (m_dashTimer <= 0.f)
			EndDash();
	}
	else
	{
		ClipVelocityToObstacles(actualVelocity, groundNormal, frameTime);
	}

	// Jump before the ground friction, so that a buffered jump keeps all the landing speed
	const bool hasJumped = TryJump(isGrounded);
	m_jumpBufferTimer = std::max(m_jumpBufferTimer - frameTime, 0.f);
	if (hasJumped)
	{
		UpdateStance();
		return;
	}

	const Vec2 wishDirection = GetWishDirection();
	const bool hasLaunched = TryDash(wishDirection, isGrounded);
	m_dashBufferTimer = std::max(m_dashBufferTimer - frameTime, 0.f);

	if (m_state != EMovementState::Dashing)
		UpdateSlideState(isGrounded);
	UpdateStance();

	if (hasLaunched)
		return;

	switch (m_state)
	{
		case EMovementState::Grounded:
			UpdateGroundVelocity(wishDirection, frameTime);
			break;
		case EMovementState::Airborne:
			UpdateAirVelocity(wishDirection, frameTime);
			break;
		case EMovementState::Sliding:
			UpdateSlideVelocity(wishDirection, groundNormal, frameTime);
			break;
		case EMovementState::Dashing:
			break; // Constant velocity
	}

	if (m_state == EMovementState::Dashing && !isGrounded)
	{
		ApplyGravity(kDashGravity);
	}
	else
	{
		const bool isFalling = !isGrounded && m_takeoffTimer <= 0.f && actualVelocity.z < 0.f;
		ApplyGravity(isFalling ? m_fallGravity : m_riseGravity);
	}

	m_pCharacterController->SetVelocity(Vec3(m_velocity.x, m_velocity.y, 0.f));
}

Vec2 CPlayerComponent::GetWishDirection() const
{
	const Vec3 localDirection(m_inputRight - m_inputLeft, m_inputForward - m_inputBack, 0.f);
	const Vec3 worldDirection = m_pEntity->GetWorldRotation() * localDirection;

	const Vec2 direction(worldDirection.x, worldDirection.y);
	const float length = direction.GetLength();
	return length > 0.01f ? direction * (1.f / length) : Vec2(0.f, 0.f);
}

void CPlayerComponent::ClipVelocityToObstacles(const Vec3& actualVelocity, const Vec3& groundNormal, float frameTime)
{
	// Without this, running into a wall would store speed and release it at the end of the wall
	const Vec2 actual(actualVelocity.x, actualVelocity.y);

	// The physics projects the velocity onto the ground, which slows it horizontally on slopes: this is not an obstacle
	const Vec2 slope(groundNormal.x, groundNormal.y);
	const Vec2 expected = m_velocity - slope * slope.Dot(m_velocity);
	const bool isBlocked = (expected - actual).GetLength() > kBlockedSpeedGap && actual.GetLength() < expected.GetLength();

	m_blockedTime = isBlocked ? m_blockedTime + frameTime : 0.f;
	if (m_blockedTime >= kBlockedTime)
		m_velocity = MoveTowards(actual, m_velocity, kBlockedSpeedGap);
}

void CPlayerComponent::UpdateGroundVelocity(const Vec2& wishDirection, float frameTime)
{
	if (wishDirection.GetLength() <= 0.f)
	{
		m_velocity = MoveTowards(m_velocity, Vec2(0.f, 0.f), m_groundFriction * frameTime);
		return;
	}

	const float runSpeed = m_isLow ? m_crouchSpeed : m_maxRunSpeed;

	// Speed gained above the run speed fades slowly instead of being cut
	const float targetSpeed = std::max(runSpeed, m_velocity.GetLength() - m_overspeedFriction * frameTime);
	m_velocity = MoveTowards(m_velocity, wishDirection * targetSpeed, m_groundAcceleration * frameTime);
}

void CPlayerComponent::UpdateAirVelocity(const Vec2& wishDirection, float frameTime)
{
	// No input keeps the momentum, and steering never raises it above the current speed
	const float maxSpeed = std::max(m_maxRunSpeed, m_velocity.GetLength());
	m_velocity = m_velocity + wishDirection * (m_airAcceleration * frameTime);

	const float speed = m_velocity.GetLength();
	if (speed > maxSpeed)
		m_velocity = m_velocity * (maxSpeed / speed);
}

void CPlayerComponent::UpdateSlideVelocity(const Vec2& wishDirection, const Vec3& groundNormal, float frameTime)
{
	const float entrySpeed = m_velocity.GetLength();

	// Gravity pulls along the horizontal part of the ground normal: faster downhill, slower uphill
	const Vec2 downhill(groundNormal.x, groundNormal.y);
	m_velocity = m_velocity + downhill * (groundNormal.z * m_slideSlopeAcceleration * frameTime);
	m_velocity = MoveTowards(m_velocity, Vec2(0.f, 0.f), m_slideFriction * frameTime);

	float speed = m_velocity.GetLength();
	const float maxSpeed = std::max(m_slideMaxSlopeSpeed, entrySpeed);
	if (speed > maxSpeed)
	{
		m_velocity = m_velocity * (maxSpeed / speed);
		speed = maxSpeed;
	}

	// Steering turns the slide without changing its speed
	const Vec2 steered = m_velocity + wishDirection * (m_slideSteering * frameTime);
	const float steeredSpeed = steered.GetLength();
	if (steeredSpeed > 0.01f && steered.Dot(m_velocity) > 0.f)
		m_velocity = steered * (speed / steeredSpeed);
}

void CPlayerComponent::UpdateSlideState(bool isGrounded)
{
	const float speed = m_velocity.GetLength();

	if (m_state == EMovementState::Sliding)
	{
		// The coyote time absorbs the short losses of contact on bumps
		const bool hasGround = isGrounded || m_coyoteTimer > 0.f;
		if (m_wantsSlide && hasGround && speed >= m_slideEndSpeed)
			return;

		// Out of speed: ask for a new key press. Otherwise a held key slides again on landing.
		if (speed < m_slideEndSpeed)
			m_wantsSlide = false;
	}

	if (!isGrounded)
	{
		m_state = EMovementState::Airborne;
		return;
	}

	if (!m_wantsSlide || speed < m_slideMinSpeed)
	{
		m_state = EMovementState::Grounded;
		return;
	}

	m_state = EMovementState::Sliding;
	if (m_slideBoostTimer <= 0.f && speed < m_slideBoostMaxSpeed)
	{
		m_velocity = m_velocity * (std::min(speed + m_slideBoost, m_slideBoostMaxSpeed) / speed);
		m_slideBoostTimer = m_slideBoostCooldown;
	}
}

bool CPlayerComponent::TryDash(const Vec2& wishDirection, bool isGrounded)
{
	if (m_dashBufferTimer <= 0.f || m_dashCooldownTimer > 0.f || m_state == EMovementState::Dashing)
		return false;

	if (!isGrounded)
	{
		if (m_airDashesLeft <= 0)
			return false;
		--m_airDashesLeft;
	}

	m_dashDirection = wishDirection;
	if (wishDirection.GetLength() <= 0.f)
	{
		// The entity only turns around the vertical axis, so its forward vector is horizontal
		const Vec3 forward = m_pEntity->GetWorldRotation() * Vec3(0.f, 1.f, 0.f);
		m_dashDirection = Vec2(forward.x, forward.y);
	}

	m_state = EMovementState::Dashing;
	m_dashBufferTimer = 0.f;
	m_dashTimer = m_dashDuration;
	m_blockedTime = 0.f;
	m_dashEntrySpeed = m_velocity.GetLength();
	m_velocity = m_dashDirection * std::max(m_dashSpeed, m_dashEntrySpeed);

	if (isGrounded)
		return false;

	// In the air, cancel the vertical speed so that the dash goes straight
	ApplyGravity(kDashGravity);
	Launch(0.f);
	return true;
}

void CPlayerComponent::EndDash()
{
	// The dash redirects the momentum and never lowers it
	m_velocity = m_dashDirection * std::max(m_dashExitSpeed, m_dashEntrySpeed);
	m_dashTimer = 0.f;
	m_dashCooldownTimer = m_dashCooldown;
	m_state = EMovementState::Airborne; // Resolved to the right state in the same frame
}

void CPlayerComponent::UpdateStance()
{
	const bool wantsLow = m_state == EMovementState::Sliding;
	if (wantsLow == m_isLow)
		return;

	if (wantsLow)
	{
		if (!m_pEntity->GetPhysics()->GetParams(&m_standingDimensions))
			return;

		// Lower the top of the collider and keep its bottom at the same place
		const Vec3 standingSize = m_standingDimensions.sizeCollider;
		const float standingHalfHeight = standingSize.z + (m_standingDimensions.bUseCapsule ? standingSize.x : 0.f);
		const float reduction = std::min(standingHalfHeight * (1.f - m_slideHeightRatio), standingSize.z * 0.9f);

		if (ResizeCollider(reduction))
			m_isLow = true;
	}
	else if (CanStandUp() && ResizeCollider(0.f))
	{
		m_isLow = false;
	}
}

bool CPlayerComponent::ResizeCollider(float reduction)
{
	IPhysicalEntity* pPhysics = m_pEntity->GetPhysics();
	if (!pPhysics)
		return false;

	const Vec3 standingSize = m_standingDimensions.sizeCollider;

	pe_player_dimensions dimensions;
	dimensions.sizeCollider = Vec3(standingSize.x, standingSize.y, standingSize.z - reduction);
	dimensions.heightCollider = m_standingDimensions.heightCollider - reduction;
	dimensions.headHeight = m_standingDimensions.headHeight - 2.f * reduction;
	return pPhysics->SetParams(&dimensions) != 0;
}

bool CPlayerComponent::CanStandUp() const
{
	const Vec3 size = m_standingDimensions.sizeCollider;
	const float halfHeight = size.z + (m_standingDimensions.bUseCapsule ? size.x : 0.f);
	const float center = m_standingDimensions.heightCollider;
	const Vec3 position = m_pEntity->GetWorldPos();

	// Vertical rays from the lower part of the standing collider to its top: one in the center, four near the edge
	const float edge = size.x * 0.7f;
	const Vec2 offsets[] = { Vec2(0.f, 0.f), Vec2(edge, 0.f), Vec2(-edge, 0.f), Vec2(0.f, edge), Vec2(0.f, -edge) };
	for (const Vec2& offset : offsets)
	{
		const Vec3 origin(position.x + offset.x, position.y + offset.y, position.z + center - halfHeight * 0.5f);
		const Vec3 direction(0.f, 0.f, halfHeight * 1.5f);

		ray_hit hit;
		if (gEnv->pPhysicalWorld->RayWorldIntersection(origin, direction, ent_static | ent_terrain | ent_rigid | ent_sleeping_rigid, rwi_stop_at_pierceable, &hit, 1, m_pEntity->GetPhysics()) > 0)
			return false;
	}
	return true;
}

void CPlayerComponent::Camera(float frameTime)
{
	Ang3 rotationAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	rotationAngle.x += m_mouseDeltaRotation.x * m_rotationSpeed;
	rotationAngle.y = CLAMP(rotationAngle.y + m_mouseDeltaRotation.y * m_rotationSpeed, m_rotationLimitsMinPitch, m_rotationLimitsMaxPitch);
	rotationAngle.z = 0;
	m_lookOrientation = Quat(CCamera::CreateOrientationYPR(rotationAngle));

	Ang3 yawAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	yawAngle.y = 0;
	const Quat finalYaw = Quat(CCamera::CreateOrientationYPR(yawAngle));
	m_pEntity->SetRotation(finalYaw);

	Ang3 pitchAngle = CCamera::CreateAnglesYPR(Matrix33(m_lookOrientation));
	pitchAngle.x = 0;
	Matrix34 finalCamMatrix;

	const float targetDrop = m_isLow ? m_slideCameraDrop : 0.f;
	const float dropStep = kCameraDropSpeed * frameTime;
	m_cameraDrop += CLAMP(targetDrop - m_cameraDrop, -dropStep, dropStep);
	finalCamMatrix.SetTranslation(m_cameraDefaultPos - Vec3(0.f, 0.f, m_cameraDrop));

	Matrix33 camRotation = CCamera::CreateOrientationYPR(pitchAngle);
	finalCamMatrix.SetRotation33(camRotation);
	m_pCameraComponent->SetTransformMatrix(finalCamMatrix);
}

bool CPlayerComponent::TryJump(bool isGrounded)
{
	if (m_jumpBufferTimer <= 0.f)
		return false;

	if (isGrounded || m_coyoteTimer > 0.f)
	{
		Jump(m_jumpHeight);
		return true;
	}

	if (m_airJumpsLeft > 0)
	{
		--m_airJumpsLeft;
		Jump(m_airJumpHeight);
		return true;
	}

	return false;
}

void CPlayerComponent::Jump(float height)
{
	if (m_state == EMovementState::Dashing)
		EndDash();

	m_state = EMovementState::Airborne;
	m_jumpBufferTimer = 0.f;
	m_coyoteTimer = 0.f;
	m_takeoffTimer = kTakeoffTime;

	ApplyGravity(m_riseGravity);
	Launch(sqrtf(2.f * m_riseGravity * height));
}

void CPlayerComponent::Launch(float verticalSpeed)
{
	// iJump = 1 sets the velocity instantly: it replaces the vertical speed and keeps the horizontal momentum
	pe_action_move move;
	move.iJump = 1;
	move.dir = Vec3(m_velocity.x, m_velocity.y, verticalSpeed);
	m_pEntity->GetPhysics()->Action(&move);
}

void CPlayerComponent::ApplyGravity(float gravity)
{
	if (gravity == m_appliedGravity)
		return;

	// The acceleration curves live in this component, so the physics must follow the requested velocity exactly
	pe_player_dynamics dynamics;
	dynamics.gravity = Vec3(0.f, 0.f, -gravity);
	dynamics.kInertia = 0.f;
	dynamics.kInertiaAccel = 0.f;
	dynamics.kAirControl = 1.f;
	dynamics.kAirResistance = 0.f;
	if (m_pEntity->GetPhysics()->SetParams(&dynamics))
		m_appliedGravity = gravity;
}

void CPlayerComponent::Reset()
{
	m_inputForward = m_inputBack = m_inputRight = m_inputLeft = 0.f;
	m_velocity = ZERO;
	m_blockedTime = 0.f;
	m_coyoteTimer = 0.f;
	m_jumpBufferTimer = 0.f;
	m_takeoffTimer = 0.f;
	m_airJumpsLeft = 0;
	m_state = EMovementState::Airborne;
	m_wantsSlide = false;
	m_slideBoostTimer = 0.f;
	m_cameraDrop = 0.f;
	m_dashTimer = 0.f;
	m_dashCooldownTimer = 0.f;
	m_dashBufferTimer = 0.f;
	m_airDashesLeft = 0;

	if (m_isLow)
	{
		ResizeCollider(0.f);
		m_isLow = false;
	}

	m_appliedGravity = 0.f; // The physics may have been rebuilt: send the parameters again
	m_mouseDeltaRotation = ZERO;
	m_lookOrientation = IDENTITY;

	Matrix34 camDefaultMatrix;
	camDefaultMatrix.SetTranslation(m_cameraDefaultPos);
	camDefaultMatrix.SetRotation33(Matrix33(m_pEntity->GetWorldRotation()));
	m_pCameraComponent->SetTransformMatrix(camDefaultMatrix);
}
